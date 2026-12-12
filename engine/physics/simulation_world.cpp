#include <kinetik/physics/simulation_world.hpp>

#include <kinetik/physics/box_geometry.hpp>
#include <kinetik/physics/jolt_runtime.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

namespace kinetik::physics {
namespace {

constexpr JPH::ObjectLayer stationary = 0;
constexpr JPH::ObjectLayer moving = 1;
constexpr JPH::uint maxBodies = serialization::maxCollisionBoxes;
constexpr JPH::uint maxContacts = 16384;

JPH::Vec3 vector3(const std::array<float, 3>& v)
{
    return {v[0], v[1], v[2]};
}

struct Binding {
    world::EntityHandle entity;
    JPH::BodyID body;
};

} // namespace

struct SimulationWorld::Impl final : JPH::ContactListener {
    std::unique_ptr<world::World> scene;
    core::SimulationTicks time{};
    std::vector<BodyState> states;
    std::vector<Binding> bindings;
    std::vector<ContactEvent> events;
    std::array<core::Uuid, maxBodies> ids{};
    bool overflow = false;
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback temporary{8 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;

    explicit Impl(const world::World& source) : scene{source.clone()}
    {
        layers.MapObjectToBroadPhaseLayer(stationary, JPH::BroadPhaseLayer{0});
        layers.MapObjectToBroadPhaseLayer(moving, JPH::BroadPhaseLayer{1});
        pairs.EnableCollision(stationary, moving);
        pairs.EnableCollision(moving, moving);
        filter.emplace(layers, 2, pairs, 2);
        system.Init(maxBodies, 0, maxContacts, maxContacts, layers, *filter, pairs);
        system.SetGravity({0.0f, -9.81f, 0.0f});
        events.reserve(2 * maxContacts);
        system.SetContactListener(this);
    }

    ~Impl() override
    {
        system.SetContactListener(nullptr);
        auto& bodies = system.GetBodyInterface();
        for (const auto& binding : bindings) {
            bodies.RemoveBody(binding.body);
            bodies.DestroyBody(binding.body);
        }
    }

    void populate()
    {
        scene->forEach([&](const auto& entity, const auto& id) {
            if (scene->boxCollider(entity).value()) {
                if (states.size() == maxBodies) {
                    throw std::runtime_error{"Too many simulation bodies"};
                }
                states.push_back({id, scene->rigidBody(entity).value().value_or(world::RigidBody{}).motion});
            }
        });
        std::ranges::sort(states, {}, &BodyState::id);
        bindings.reserve(states.size());
        std::map<world::BoxHalfExtents, JPH::RefConst<JPH::Shape>> shapes;
        for (auto& state : states) {
            const auto entity = scene->find(state.id).value();
            for (auto parent = scene->parent(entity).value(); parent; parent = scene->parent(*parent).value()) {
                const auto ancestor = scene->rigidBody(*parent).value();
                if (ancestor && ancestor->motion != world::MotionType::staticBody) {
                    throw std::runtime_error{"Collider under a moving body: " + core::uuidString(state.id)};
                }
            }
            const auto matrix = scene->worldMatrix(entity);
            if (!matrix) {
                throw std::runtime_error{"Cannot resolve simulation pose: " + core::uuidString(state.id)};
            }
            const auto box = worldBox(state.id, scene->boxCollider(entity).value().value(), *matrix);
            auto& shape = shapes[box.halfExtents];
            if (!shape) {
                const float radius = std::min(JPH::cDefaultConvexRadius, std::ranges::min(box.halfExtents) * 0.5f);
                shape = new JPH::BoxShape{vector3(box.halfExtents), radius};
            }
            const auto config = scene->rigidBody(entity).value().value_or(world::RigidBody{});
            const bool fixed = config.motion == world::MotionType::staticBody;
            const bool dynamic = config.motion == world::MotionType::dynamic;
            const auto motion = fixed ? JPH::EMotionType::Static :
                                dynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic;
            // A reflected box is symmetric. Keep the original mesh rotation for moving roots.
            const auto rotation = fixed ? box.rotation : scene->localTransform(entity).value().value().rotation;
            JPH::BodyCreationSettings settings{shape.GetPtr(), vector3(box.center),
                JPH::Quat{rotation[0], rotation[1], rotation[2], rotation[3]}.Normalized(),
                motion, fixed ? stationary : moving};
            settings.mFriction = config.friction;
            settings.mRestitution = config.restitution;
            if (dynamic) {
                settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                settings.mMassPropertiesOverride.mMass = config.massKg;
                if (config.continuous) {
                    settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
                }
            }
            const auto id = system.GetBodyInterface().CreateAndAddBody(settings,
                fixed ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
            if (id.IsInvalid()) {
                throw std::runtime_error{"Cannot create simulation body: " + core::uuidString(state.id)};
            }
            bindings.push_back({entity, id});
            ids[id.GetIndex()] = state.id;
            state.active = system.GetBodyInterface().IsActive(id);
        }
        if (!bindings.empty()) {
            system.OptimizeBroadPhase();
        }
    }

    void record(JPH::BodyID a, JPH::BodyID b, ContactPhase phase)
    {
        // Callbacks run inside Update with Jolt locks held. Never query bodies or allocate here.
        if (events.size() == events.capacity()) {
            overflow = true;
            return;
        }
        const auto [first, second] = std::minmax(ids[a.GetIndex()], ids[b.GetIndex()]);
        events.push_back({first, second, phase});
    }

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b,
                        const JPH::ContactManifold&, JPH::ContactSettings&) override
    {
        record(a.GetID(), b.GetID(), ContactPhase::begin);
    }

    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b,
                            const JPH::ContactManifold&, JPH::ContactSettings&) override
    {
        record(a.GetID(), b.GetID(), ContactPhase::persist);
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
    {
        record(pair.GetBody1ID(), pair.GetBody2ID(), ContactPhase::end);
    }

    void step()
    {
        events.clear();
        if (system.Update(core::simulationStepSeconds, 1, &temporary, &jobs) != JPH::EPhysicsUpdateError::None ||
            overflow) {
            throw std::runtime_error{"Physics step exceeded contact capacity"};
        }
        const auto& bodies = system.GetBodyInterface();
        for (std::size_t i = 0; i < states.size(); ++i) {
            auto& state = states[i];
            if (state.motion == world::MotionType::staticBody) {
                continue;
            }
            const auto& [entity, id] = bindings[i];
            JPH::RVec3 position;
            JPH::Quat rotation;
            bodies.GetPositionAndRotation(id, position, rotation);
            auto pose = scene->localTransform(entity).value().value();
            pose.position = {position.GetX(), position.GetY(), position.GetZ()};
            pose.rotation = {rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()};
            if (!scene->setLocalTransform(entity, pose)) {
                throw std::runtime_error{"Invalid simulated transform: " + core::uuidString(state.id)};
            }
            const auto v = bodies.GetLinearVelocity(id);
            state.velocityMps = {v.GetX(), v.GetY(), v.GetZ()};
            state.active = bodies.IsActive(id);
        }
        time += core::simulationStep;
    }
};

SimulationWorld::SimulationWorld(const JoltRuntime&, const world::World& source)
    : impl_{std::make_unique<Impl>(source)}
{
    impl_->populate();
}

SimulationWorld::~SimulationWorld() = default;

void SimulationWorld::step() { impl_->step(); }
const world::World& SimulationWorld::world() const noexcept { return *impl_->scene; }
core::SimulationTicks SimulationWorld::elapsed() const noexcept { return impl_->time; }
std::span<const BodyState> SimulationWorld::bodies() const noexcept { return impl_->states; }
std::span<const ContactEvent> SimulationWorld::contacts() const noexcept { return impl_->events; }

bool SimulationWorld::setKinematicVelocity(const core::Uuid& id, std::array<float, 3> velocityMps)
{
    const auto& states = impl_->states;
    const auto found = std::ranges::lower_bound(states, id, {}, &BodyState::id);
    if (found == states.end() || found->id != id || found->motion != world::MotionType::kinematic ||
        !std::ranges::all_of(velocityMps, [](float value) { return std::isfinite(value); }) ||
        !(std::hypot(velocityMps[0], velocityMps[1], velocityMps[2]) <= 500.0f)) {
        return false;
    }
    const auto index = static_cast<std::size_t>(found - states.begin());
    impl_->system.GetBodyInterface().SetLinearVelocity(impl_->bindings[index].body, vector3(velocityMps));
    return true;
}

} // namespace kinetik::physics
