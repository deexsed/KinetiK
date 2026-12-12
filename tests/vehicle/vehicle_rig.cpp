#include "vehicle_rig.hpp"
#include "vehicle_drive.hpp"

#include <kinetik/core/time.hpp>

#include <Jolt/Jolt.h>
#include "../physics/fixture/static_box.hpp"

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace kinetik::test {
namespace {

constexpr JPH::ObjectLayer ground = 0;
constexpr JPH::ObjectLayer moving = 1;
const JPH::Vec3 worldUp{0, 1, 0};
const JPH::Vec3 localForward{0, 0, -1};
constexpr float chassisHalfWidth = 0.78f;
constexpr float chassisHalfHeight = 0.26f;

JPH::Vec3 vec3(const Vector3& value)
{
    return {value[0], value[1], value[2]};
}

Vector3 coordinates(JPH::RVec3Arg value)
{
    return {static_cast<float>(value.GetX()), static_cast<float>(value.GetY()), static_cast<float>(value.GetZ())};
}

bool finite(const Vector3& vector)
{
    return std::ranges::all_of(vector, [](float value) { return std::isfinite(value); });
}

class BarrierContact final : public JPH::ContactListener {
public:
    explicit BarrierContact(JPH::BodyID barrier) : barrier_{barrier} {}

    bool contacted = false;

    void OnContactAdded(const JPH::Body& first, const JPH::Body& second,
                        const JPH::ContactManifold&, JPH::ContactSettings&) override
    {
        contacted |= first.GetID() == barrier_ || second.GetID() == barrier_;
    }

    void OnContactPersisted(const JPH::Body& first, const JPH::Body& second,
                            const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override
    {
        OnContactAdded(first, second, manifold, settings);
    }

private:
    JPH::BodyID barrier_;
};

} // namespace

struct VehicleRig::World {
    World(VehicleKind kind, std::span<const serialization::StaticBox> geometry,
          Vector3 spawn, std::size_t barrierIndex);
    ~World()
    {
        vehicle.reset();
        physics.SetContactListener(nullptr);
    }

    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broadPhaseFilter;
    JPH::TempAllocatorImpl temporary{1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    std::optional<BarrierContact> contact;
    JPH::PhysicsSystem physics;
    std::optional<kinetik::physics::detail::VehicleDrive> vehicle;
    JPH::BodyID chassis;
    JPH::BodyID barrier;
};

VehicleRig::World::World(VehicleKind kind, std::span<const serialization::StaticBox> geometry,
                          Vector3 spawn, std::size_t barrierIndex)
{
    if (barrierIndex >= geometry.size() || geometry.size() >= 128) {
        throw std::invalid_argument{"Vehicle fixture requires a barrier and fewer than 128 static bodies"};
    }
    if (!finite(spawn)) {
        throw std::invalid_argument{"Vehicle spawn position must be finite"};
    }
    layers.MapObjectToBroadPhaseLayer(ground, JPH::BroadPhaseLayer{0});
    layers.MapObjectToBroadPhaseLayer(moving, JPH::BroadPhaseLayer{1});
    pairs.EnableCollision(ground, moving);
    physics.Init(128, 1, 256, 256, layers, broadPhaseFilter.emplace(layers, 2, pairs, 2), pairs);
    physics.SetGravity({0.0f, -9.81f, 0.0f});
    auto& bodies = physics.GetBodyInterface();
    for (std::size_t index = 0; index < geometry.size(); ++index) {
        const auto id = addStaticBox(bodies, geometry[index], ground);
        if (index == barrierIndex) {
            barrier = id;
        }
    }
    contact.emplace(barrier);
    physics.SetContactListener(&*contact);

    const JPH::RefConst<JPH::Shape> box =
        new JPH::BoxShape({chassisHalfWidth, chassisHalfHeight, chassisHalfLength});
    JPH::BodyCreationSettings chassisSettings{
        box.GetPtr(), vec3(spawn), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, moving};
    chassisSettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    chassisSettings.mMassPropertiesOverride.mMass = kind == VehicleKind::tracked ? 2400.0f : 1250.0f;
    chassis = bodies.CreateAndAddBody(chassisSettings, JPH::EActivation::Activate);
    if (chassis.IsInvalid()) {
        throw std::runtime_error{"Jolt could not create the chassis"};
    }
    vehicle.emplace(physics, chassis, kinetik::physics::vehicleTuning(kind));
    physics.OptimizeBroadPhase();
}

VehicleRig::VehicleRig(VehicleKind kind, std::span<const serialization::StaticBox> geometry,
                       Vector3 spawn, std::size_t barrierIndex)
    : world_{std::make_unique<World>(kind, geometry, spawn, barrierIndex)}
{
}

VehicleRig::~VehicleRig() = default;

void VehicleRig::step(DriverInput input)
{
#ifdef TRACY_ENABLE
    ZoneScopedN("Vehicle physics tick");
#endif
    auto& world = *world_;
    if (!world.vehicle->control(input)) {
        throw std::invalid_argument{"Vehicle driver input is outside the normalized range"};
    }
    world.vehicle->beforeStep();
    world.contact->contacted = false;
    const auto error = world.physics.Update(core::simulationStepSeconds, 1, &world.temporary, &world.jobs);
    if (error != JPH::EPhysicsUpdateError::None) {
        throw std::runtime_error{"Jolt vehicle step exceeded configured physics capacity"};
    }
    world.vehicle->afterStep();
}

ChassisState VehicleRig::state() const
{
    const auto& world = *world_;
    const auto& bodies = world.physics.GetBodyInterface();
    JPH::RVec3 position;
    JPH::Quat rotation;
    JPH::Vec3 linearVelocity;
    JPH::Vec3 angularVelocity;
    bodies.GetPositionAndRotation(world.chassis, position, rotation);
    bodies.GetLinearAndAngularVelocity(world.chassis, linearVelocity, angularVelocity);
    return {coordinates(position), {rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW()},
            coordinates(linearVelocity), coordinates(angularVelocity)};
}

void VehicleRig::restoreState(const ChassisState& state)
{
    const auto& [x, y, z, w] = state.rotation;
    const JPH::Quat rotation{x, y, z, w};
    if (!finite(state.position) || !finite(state.linearVelocity) || !finite(state.angularVelocity) ||
        !rotation.IsNormalized(0.005f)) {
        throw std::invalid_argument{"Invalid vehicle state for reconciliation"};
    }
    auto& world = *world_;
    auto& bodies = world.physics.GetBodyInterface();
    bodies.SetPositionRotationAndVelocity(
        world.chassis, vec3(state.position), rotation.Normalized(),
        vec3(state.linearVelocity), vec3(state.angularVelocity));
    bodies.InvalidateContactCache(world.chassis);
}

void VehicleRig::setBarrier(bool enabled)
{
    auto& world = *world_;
    auto& bodies = world.physics.GetBodyInterface();
    if (enabled && !bodies.IsAdded(world.barrier)) {
        bodies.AddBody(world.barrier, JPH::EActivation::DontActivate);
    } else if (!enabled && bodies.IsAdded(world.barrier)) {
        bodies.RemoveBody(world.barrier);
    }
}

bool VehicleRig::barrierContact() const
{
    return world_->contact->contacted;
}

bool VehicleRig::barrierEnabled() const
{
    return world_->physics.GetBodyInterface().IsAdded(world_->barrier);
}

std::size_t VehicleRig::suspensionContacts() const
{
    return world_->vehicle->state().contacts;
}

CameraSample VehicleRig::camera(float orbitRadians) const
{
    const auto& world = *world_;
    const auto& bodies = world.physics.GetBodyInterface();
    const auto rotation = bodies.GetRotation(world.chassis);
    auto forward = rotation * localForward;
    forward.SetY(0.0f);
    forward = forward.NormalizedOr(localForward);
    const auto focus = bodies.GetPosition(world.chassis) + 0.65f * worldUp;
    const auto direction = JPH::Quat::sRotation(worldUp, orbitRadians) * (-5.5f * forward) + 1.5f * worldUp;
    JPH::RayCastResult hit;
    const bool clipped = world.physics.GetNarrowPhaseQuery().CastRay(
        {focus, direction}, hit, {}, {}, JPH::IgnoreSingleBodyFilter{world.chassis});
    constexpr float clearance = 0.15f;
    const auto fraction = clipped ? std::max(0.0f, hit.mFraction - clearance / direction.Length()) : 1.0f;
    return {coordinates(focus), coordinates(focus + fraction * direction), clipped};
}

} // namespace kinetik::test
