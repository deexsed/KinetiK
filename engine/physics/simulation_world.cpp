#include <kinetik/physics/simulation_world.hpp>

#include <kinetik/physics/box_geometry.hpp>
#include <kinetik/physics/jolt_runtime.hpp>

#include "vehicle_drive.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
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

std::array<float, 3> components(JPH::Vec3Arg value)
{
    return {value.GetX(), value.GetY(), value.GetZ()};
}

float boxRadius(const world::BoxHalfExtents& extents)
{
    return std::min(JPH::cDefaultConvexRadius, std::ranges::min(extents) * 0.5f);
}

void validateCast(const std::array<float, 3>& origin, const std::array<float, 3>& displacement)
{
    for (std::size_t i = 0; i < origin.size(); ++i) {
        constexpr double limit = 100'000;
        if (!(std::abs(origin[i]) <= limit && std::abs(double{origin[i]} + displacement[i]) <= limit)) {
            throw std::invalid_argument{"Physics cast endpoint outside world bounds"};
        }
    }
    if (std::hypot(displacement[0], displacement[1], displacement[2]) < 1e-6f) {
        throw std::invalid_argument{"Physics cast needs a nonzero displacement"};
    }
}

class CastFilter final : public JPH::BodyFilter {
public:
    CastFilter(const QueryFilter& filter, const std::array<core::Uuid, maxBodies>& ids) : filter_{filter}, ids_{ids} {}

    bool ShouldCollide(const JPH::BodyID& body) const override
    {
        return !filter_.ignore || *filter_.ignore != ids_[body.GetIndex()];
    }

    bool ShouldCollideLocked(const JPH::Body& body) const override
    {
        return body.IsStatic() ? filter_.staticBodies : body.IsDynamic() ? filter_.dynamicBodies : filter_.kinematicBodies;
    }

private:
    const QueryFilter& filter_;
    const std::array<core::Uuid, maxBodies>& ids_;
};

struct Binding {
    world::EntityHandle entity;
    JPH::BodyID body;
    JPH::RVec3 spawnPosition;
    JPH::Quat spawnRotation;
};

class SpawnOverlap final : public JPH::CollideShapeCollector {
public:
    explicit SpawnOverlap(float floorSlop) : floorSlop_{floorSlop} {}

    void OnBody(const JPH::Body& body) override { staticBody_ = body.IsStatic(); }

    void AddHit(const JPH::CollideShapeResult& hit) override
    {
        const auto outward = -hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero());
        const float allowedPenetration = staticBody_ && outward.GetY() > 0.7f ? floorSlop_ : 0.0f;
        if (hit.mPenetrationDepth > allowedPenetration) {
            ForceEarlyOut();
        }
    }

private:
    float floorSlop_;
    bool staticBody_ = false;
};

} // namespace

struct SimulationWorld::Impl final : JPH::ContactListener {
    std::unique_ptr<world::World> scene;
    core::SimulationTicks time{};
    std::vector<BodyState> states;
    std::vector<Binding> bindings;
    std::vector<SegmentState> segments;
    std::vector<std::uint32_t> pendingDamage;
    std::vector<SegmentChange> changes;
    bool hasDamage = false;
    std::map<std::pair<core::Uuid, core::Uuid>, JPH::Ref<JPH::TwoBodyConstraint>> constraints;
    std::vector<ContactEvent> events;
    std::array<core::Uuid, maxBodies> ids{};
    bool overflow = false;
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> filter;
    JPH::TempAllocatorImplWithMallocFallback temporary{8 * 1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem system;
    std::map<core::Uuid, detail::VehicleDrive> vehicles;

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
        vehicles.clear();
        system.SetContactListener(nullptr);
        for (const auto& entry : constraints) {
            system.RemoveConstraint(entry.second.GetPtr());
        }
        constraints.clear();
        auto& bodies = system.GetBodyInterface();
        for (const auto& binding : bindings) {
            bodies.RemoveBody(binding.body);
            bodies.DestroyBody(binding.body);
        }
    }

    [[nodiscard]] std::optional<std::size_t> bodyIndex(const core::Uuid& id) const
    {
        const auto found = std::ranges::lower_bound(states, id, {}, &BodyState::id);
        if (found == states.end() || found->id != id) {
            return {};
        }
        return static_cast<std::size_t>(found - states.begin());
    }

    [[nodiscard]] JPH::BodyID bodyId(const core::Uuid& id) const
    {
        const auto index = bodyIndex(id);
        return index ? bindings[*index].body : JPH::BodyID{};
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
            if (const auto segment = scene->destructibleSegment(entity).value()) {
                segments.push_back({state.id, segment->health});
            }
            validateColliderHierarchy(*scene, entity);
            const auto matrix = scene->worldMatrix(entity);
            if (!matrix) {
                throw std::runtime_error{"Cannot resolve simulation pose: " + core::uuidString(state.id)};
            }
            const auto box = worldBox(state.id, scene->boxCollider(entity).value().value(), *matrix);
            auto& shape = shapes[box.halfExtents];
            if (!shape) {
                shape = new JPH::BoxShape{vector3(box.halfExtents), boxRadius(box.halfExtents)};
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
            bindings.push_back({entity, id, settings.mPosition, settings.mRotation});
            ids[id.GetIndex()] = state.id;
            state.active = system.GetBodyInterface().IsActive(id);
        }
        pendingDamage.resize(segments.size());
        changes.reserve(segments.size());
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

    void vehicleContact(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& contact,
                        JPH::ContactSettings& settings)
    {
        if (vehicles.empty() || a.IsStatic() == b.IsStatic()) {
            return;
        }
        const auto& chassis = a.IsStatic() ? b : a;
        const auto it = vehicles.find(ids[chassis.GetID().GetIndex()]);
        if (it != vehicles.end()) {
            const auto outward = a.IsStatic() ? contact.mWorldSpaceNormal : -contact.mWorldSpaceNormal;
            const auto right = chassis.GetRotation() * JPH::Vec3::sAxisX();
            if (it->second.sideContact(right.Dot(outward))) {
                settings.mCombinedFriction = 0;
            }
        }
    }

    void OnContactAdded(const JPH::Body& a, const JPH::Body& b,
                        const JPH::ContactManifold& contact, JPH::ContactSettings& settings) override
    {
        vehicleContact(a, b, contact, settings);
        record(a.GetID(), b.GetID(), ContactPhase::begin);
    }

    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b,
                            const JPH::ContactManifold& contact, JPH::ContactSettings& settings) override
    {
        vehicleContact(a, b, contact, settings);
        record(a.GetID(), b.GetID(), ContactPhase::persist);
    }

    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
    {
        record(pair.GetBody1ID(), pair.GetBody2ID(), ContactPhase::end);
    }

    void removeSegment(const Binding& binding)
    {
        // Preserve Transform and identity so children and references remain valid.
        const auto& entity = binding.entity;
        const auto body = binding.body;
        scene->setDestructibleSegment(entity, std::nullopt).value();
        scene->setRigidBody(entity, std::nullopt).value();
        scene->setBoxCollider(entity, std::nullopt).value();
        scene->setMeshAsset(entity, std::nullopt).value();

        JPH::AABox bounds;
        {
            const JPH::BodyLockRead lock{system.GetBodyLockInterface(), body};
            if (!lock.Succeeded()) {
                throw std::runtime_error{"Missing segment body"};
            }
            bounds = lock.GetBody().GetWorldSpaceBounds();
        }
        auto& bodies = system.GetBodyInterface();
        bodies.RemoveBody(body);
        bodies.DestroyBody(body);
        // Removing a static support does not wake the bodies resting on it.
        bounds.ExpandBy(JPH::Vec3::sReplicate(system.GetPhysicsSettings().mSpeculativeContactDistance));
        bodies.ActivateBodiesInAABox(bounds, {}, JPH::SpecifiedObjectLayerFilter{moving});
    }

    void applyDamage()
    {
        changes.clear();
        if (!hasDamage) {
            return;
        }
        hasDamage = false;
        bool destroyed = false;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            if (pendingDamage[i] == 0) {
                continue;
            }
            auto& state = segments[i];
            state.health -= pendingDamage[i];
            pendingDamage[i] = 0;
            changes.push_back({time + core::simulationStep, state});
            destroyed |= state.health == 0;
        }
        if (!destroyed) {
            return;
        }
        const auto broken = [&](const core::Uuid& id) {
            const auto it = std::ranges::lower_bound(segments, id, {}, &SegmentState::id);
            return it != segments.end() && it->id == id && it->health == 0;
        };
        std::erase_if(constraints, [&](const auto& entry) {
            if (!broken(entry.first.first) && !broken(entry.first.second)) {
                return false;
            }
            system.GetBodyInterface().ActivateConstraint(entry.second.GetPtr());
            system.RemoveConstraint(entry.second.GetPtr());
            return true;
        });
        // Both tables are in UUID order. Compact once even on mass destruction.
        std::size_t kept = 0;
        for (std::size_t i = 0; i < states.size(); ++i) {
            if (broken(states[i].id)) {
                removeSegment(bindings[i]);
                continue;
            }
            if (i != kept) {
                bindings[kept] = bindings[i];
                states[kept] = states[i];
            }
            ++kept;
        }
        bindings.resize(kept);
        states.resize(kept);
    }

    void syncBody(std::size_t index)
    {
        auto& state = states[index];
        const auto& binding = bindings[index];
        const auto& bodies = system.GetBodyInterface();
        JPH::RVec3 position;
        JPH::Quat rotation;
        bodies.GetPositionAndRotation(binding.body, position, rotation);
        auto pose = scene->localTransform(binding.entity).value().value();
        pose.position = components(position);
        pose.rotation = {rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()};
        if (!scene->setLocalTransform(binding.entity, pose)) {
            throw std::runtime_error{"Invalid simulated transform: " + core::uuidString(state.id)};
        }
        state.velocityMps = components(bodies.GetLinearVelocity(binding.body));
        state.active = bodies.IsActive(binding.body);
    }

    void step()
    {
        if (scene->readInProgress()) {
            throw std::logic_error{"Cannot advance physics during world iteration"};
        }
        if (time == core::SimulationTicks::max()) {
            throw std::runtime_error{"Simulation tick counter exhausted"};
        }
        events.clear();
        applyDamage();
        for (auto& [id, drive] : vehicles) {
            drive.beforeStep();
        }
        if (system.Update(core::simulationStepSeconds, 1, &temporary, &jobs) != JPH::EPhysicsUpdateError::None ||
            overflow) {
            throw std::runtime_error{"Physics step exceeded contact capacity"};
        }
        for (auto& [id, drive] : vehicles) {
            drive.afterStep();
        }
        for (std::size_t i = 0; i < states.size(); ++i) {
            if (states[i].motion != world::MotionType::staticBody) {
                syncBody(i);
            }
        }
        time += core::simulationStep;
    }
};

SimulationWorld::SimulationWorld(const JoltRuntime&, const world::World& source)
    : impl_{std::make_unique<Impl>(source)}
{
    impl_->populate();
}

SimulationWorld::SimulationWorld(const JoltRuntime& runtime, const world::World& source,
                                 core::SimulationTicks tick, std::span<const SegmentState> snapshot)
    : SimulationWorld{runtime, source}
{
    if (tick == core::SimulationTicks::max() || snapshot.size() != impl_->segments.size()) {
        throw std::runtime_error{"Invalid destruction snapshot tick or segment count"};
    }
    for (std::size_t i = 0; i < snapshot.size(); ++i) {
        const auto& initial = impl_->segments[i];
        const auto& saved = snapshot[i];
        if (!saved.matches(initial.id, initial.health, tick)) {
            throw std::runtime_error{"Destruction snapshot does not match the scene"};
        }
        impl_->pendingDamage[i] = initial.health - saved.health;
        impl_->hasDamage |= impl_->pendingDamage[i] != 0;
    }
    impl_->applyDamage();
    impl_->changes.clear();
    impl_->time = tick;
}

SimulationWorld::~SimulationWorld() = default;

void SimulationWorld::step() { impl_->step(); }
const world::World& SimulationWorld::world() const noexcept { return *impl_->scene; }
core::SimulationTicks SimulationWorld::elapsed() const noexcept { return impl_->time; }
std::span<const BodyState> SimulationWorld::bodies() const noexcept { return impl_->states; }
std::span<const ContactEvent> SimulationWorld::contacts() const noexcept { return impl_->events; }
std::span<const SegmentState> SimulationWorld::segments() const noexcept { return impl_->segments; }
std::span<const SegmentChange> SimulationWorld::segmentChanges() const noexcept { return impl_->changes; }

bool SimulationWorld::attachVehicle(const core::Uuid& id, const VehicleTuning& tuning)
{
    const auto body = impl_->bodyId(id);
    if (body.IsInvalid() || impl_->vehicles.contains(id) || !validTuning(tuning) ||
        impl_->system.GetBodyInterface().GetMotionType(body) != JPH::EMotionType::Dynamic ||
        std::ranges::any_of(impl_->constraints, [&](const auto& entry) {
            return entry.first.first == id || entry.first.second == id;
        })) {
        return false;
    }
    const auto& scene = *impl_->scene;
    const auto entity = scene.find(id).value();
    const auto scale = scene.localTransform(entity).value().value().scale;
    const auto extents = scene.boxCollider(entity).value().value();
    if (!std::ranges::all_of(scale, [](float value) { return value > 0; }) ||
        std::abs(tuning.centerOfMassY) >= extents[1] * scale[1]) {
        return false;
    }
    impl_->vehicles.try_emplace(id, impl_->system, body, tuning);
    return true;
}

bool SimulationWorld::controlVehicle(const core::Uuid& id, VehicleControl control)
{
    const auto it = impl_->vehicles.find(id);
    return it != impl_->vehicles.end() && it->second.control(control);
}

bool SimulationWorld::respawnVehicle(const core::Uuid& id)
{
    const auto vehicle = impl_->vehicles.find(id);
    const auto index = impl_->bodyIndex(id);
    if (vehicle == impl_->vehicles.end() || !index || impl_->scene->readInProgress()) {
        return false;
    }
    const auto& binding = impl_->bindings[*index];
    const auto shape = impl_->system.GetBodyInterface().GetShape(binding.body);
    const auto center = binding.spawnPosition + binding.spawnRotation * shape->GetCenterOfMass();
    const auto spawn = JPH::RMat44::sRotationTranslation(binding.spawnRotation, center);
    // A floor supporting the chassis within the solver's penetration slop
    // does not occupy the spawn. Walls and other moving bodies still block it.
    SpawnOverlap overlap{impl_->system.GetPhysicsSettings().mPenetrationSlop};
    impl_->system.GetNarrowPhaseQuery().CollideShape(shape.GetPtr(), JPH::Vec3::sOne(), spawn, {}, center,
                                                    overlap, {}, {}, JPH::IgnoreSingleBodyFilter{binding.body});
    if (overlap.ShouldEarlyOut()) {
        return false;
    }

    vehicle->second.respawn(binding.spawnPosition, binding.spawnRotation);
    for (auto& [pair, constraint] : impl_->constraints) {
        if (pair.first == id || pair.second == id) {
            constraint->ResetWarmStart();
        }
    }
    impl_->syncBody(*index);
    return true;
}

std::optional<VehicleState> SimulationWorld::vehicleState(const core::Uuid& id) const
{
    const auto it = impl_->vehicles.find(id);
    return it == impl_->vehicles.end() ? std::nullopt : std::optional{it->second.state()};
}

bool SimulationWorld::queueDamage(const core::Uuid& id, std::uint32_t amount)
{
    const auto& segments = impl_->segments;
    const auto found = std::ranges::lower_bound(segments, id, {}, &SegmentState::id);
    if (!amount || found == segments.end() || found->id != id) {
        return false;
    }
    auto& pending = impl_->pendingDamage[static_cast<std::size_t>(found - segments.begin())];
    if (pending == found->health) {
        return false;
    }
    pending += std::min(amount, found->health - pending);
    impl_->hasDamage = true;
    return true;
}

bool SimulationWorld::replayStep(core::SimulationTicks tick, std::span<const SegmentChange> changes)
{
    if (impl_->scene->readInProgress() || impl_->hasDamage || changes.size() > impl_->segments.size() ||
        impl_->time == core::SimulationTicks::max() || tick != impl_->time + core::simulationStep) {
        return false;
    }
    auto states = segments();
    for (const auto& change : changes) {
        const auto& saved = change.remaining;
        const auto it = std::ranges::lower_bound(states, saved.id, {}, &SegmentState::id);
        if (change.tick != tick || it == states.end() ||
            it->id != saved.id || it->health <= saved.health) {
            return false;
        }
        states = states.subspan(static_cast<std::size_t>(it - states.begin()) + 1);
    }
    // The complete batch is valid. Stage it before step clears the last event buffer.
    for (const auto& change : changes) {
        const auto& saved = change.remaining;
        const auto it = std::ranges::lower_bound(impl_->segments, saved.id, {}, &SegmentState::id);
        impl_->pendingDamage[static_cast<std::size_t>(it - impl_->segments.begin())] = it->health - saved.health;
    }
    impl_->hasDamage = !changes.empty();
    step();
    return true;
}

std::optional<CastHit> SimulationWorld::raycast(std::array<float, 3> origin, std::array<float, 3> displacement,
                                                QueryFilter filter) const
{
    validateCast(origin, displacement);
    const JPH::RRayCast ray{vector3(origin), vector3(displacement)};
    JPH::RayCastResult hit;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, CastFilter{filter, impl_->ids})) {
        return std::nullopt;
    }
    const JPH::BodyLockRead lock{impl_->system.GetBodyLockInterface(), hit.mBodyID};
    if (!lock.Succeeded()) {
        throw std::runtime_error{"Ray hit an unavailable simulation body"};
    }
    const auto point = ray.GetPointOnRay(hit.mFraction);
    const auto normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
    return CastHit{impl_->ids[hit.mBodyID.GetIndex()], hit.mFraction, components(point), components(normal)};
}

std::optional<CastHit> SimulationWorld::castBox(const QueryBox& box, std::array<float, 3> displacement,
                                                QueryFilter filter) const
{
    validateCast(box.center, displacement);
    double normSquared = 0;
    for (const double component : box.rotationXYZW) {
        normSquared += component * component;
    }
    if (!(std::abs(normSquared - 1.0) <= 1e-6) ||
        !std::ranges::all_of(box.halfExtents, [](float extent) { return extent >= 0.001f && extent <= 10'000.0f; })) {
        throw std::invalid_argument{"Invalid physics cast box extents or rotation"};
    }
    const auto& [x, y, z, w] = box.rotationXYZW;
    const auto center = vector3(box.center);
    const auto start = JPH::RMat44::sRotationTranslation(JPH::Quat{x, y, z, w}.Normalized(), center);
    JPH::BoxShape shape{vector3(box.halfExtents), boxRadius(box.halfExtents)};
    shape.SetEmbedded();
    const JPH::RShapeCast cast{&shape, JPH::Vec3::sOne(), start, vector3(displacement)};
    JPH::ShapeCastSettings settings;
    settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
    // Retain the convex margin so coincident faces have a stable separating normal.
    settings.mUseShrunkenShapeAndConvexRadius = true;
    settings.mReturnDeepestPoint = true;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    impl_->system.GetNarrowPhaseQuery().CastShape(cast, settings, center, collector, {}, {}, CastFilter{filter, impl_->ids});
    if (!collector.HadHit()) {
        return std::nullopt;
    }
    const auto& hit = collector.mHit;
    // Jolt's axis points from the swept shape into its target. Contact points are relative to the base offset.
    const auto normal = -hit.mPenetrationAxis.NormalizedOr(cast.mDirection.Normalized());
    return CastHit{impl_->ids[hit.mBodyID2.GetIndex()], hit.mFraction, components(center + hit.mContactPointOn2),
                   components(normal)};
}

bool SimulationWorld::setKinematicVelocity(const core::Uuid& id, std::array<float, 3> velocityMps)
{
    const auto body = impl_->bodyId(id);
    auto& bodies = impl_->system.GetBodyInterface();
    if (body.IsInvalid() || bodies.GetMotionType(body) != JPH::EMotionType::Kinematic ||
        !std::ranges::all_of(velocityMps, [](float value) { return std::isfinite(value); }) ||
        !(std::hypot(velocityMps[0], velocityMps[1], velocityMps[2]) <= 500.0f)) {
        return false;
    }
    bodies.SetLinearVelocity(body, vector3(velocityMps));
    return true;
}

bool SimulationWorld::applyImpulse(const core::Uuid& id, std::array<float, 3> impulse)
{
    const auto body = impl_->bodyId(id);
    if (body.IsInvalid() || !std::ranges::all_of(impulse, [](float value) { return std::isfinite(value); })) {
        return false;
    }
    const auto delta = vector3(impulse);
    {
        const JPH::BodyLockRead lock{impl_->system.GetBodyLockInterface(), body};
        if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) {
            return false;
        }
        const auto& target = lock.GetBody();
        const auto* properties = target.GetMotionProperties();
        const auto velocity = target.GetLinearVelocity() + delta * properties->GetInverseMass();
        if (!(velocity.LengthSq() <= JPH::Square(properties->GetMaxLinearVelocity()))) {
            return false;
        }
    }
    impl_->system.GetBodyInterface().AddImpulse(body, delta);
    return true;
}

bool SimulationWorld::constrainDistance(core::Uuid first, core::Uuid second)
{
    if (second < first) {
        std::swap(first, second);
    }
    const auto key = std::pair{first, second};
    const auto a = impl_->bodyId(first);
    const auto b = impl_->bodyId(second);
    auto& bodies = impl_->system.GetBodyInterface();
    if (a.IsInvalid() || b.IsInvalid() || a == b || impl_->constraints.contains(key) ||
        impl_->constraints.size() >= maxBodies ||
        (bodies.GetMotionType(a) != JPH::EMotionType::Dynamic && bodies.GetMotionType(b) != JPH::EMotionType::Dynamic)) {
        return false;
    }
    JPH::DistanceConstraintSettings settings;
    settings.mPoint1 = bodies.GetCenterOfMassPosition(a);
    settings.mPoint2 = bodies.GetCenterOfMassPosition(b);
    JPH::Ref<JPH::TwoBodyConstraint> constraint = bodies.CreateConstraint(&settings, a, b);
    if (!constraint) {
        return false;
    }
    impl_->constraints.emplace(key, constraint);
    impl_->system.AddConstraint(constraint.GetPtr());
    bodies.ActivateConstraint(constraint.GetPtr());
    return true;
}

} // namespace kinetik::physics
