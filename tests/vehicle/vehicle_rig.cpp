#include "vehicle_rig.hpp"

#include <kinetik/core/time.hpp>

#include "../physics/fixture/jolt_runtime.hpp"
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
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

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
constexpr float suspensionFrequency = 2.0f;
constexpr float suspensionDamping = 0.65f;
constexpr float wheelRadius = 0.30f;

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

void configureWheel(JPH::WheelSettings& wheel, float x, float z)
{
    wheel.mPosition = {x, -0.16f, z};
    wheel.mWheelForward = localForward;
    wheel.mRadius = wheelRadius;
    wheel.mWidth = 0.22f;
    wheel.mSuspensionMinLength = 0.20f;
    wheel.mSuspensionMaxLength = 0.48f;
    wheel.mSuspensionSpring.mFrequency = suspensionFrequency;
    wheel.mSuspensionSpring.mDamping = suspensionDamping;
}

JPH::VehicleConstraintSettings configureVehicle(VehicleKind kind)
{
    JPH::VehicleConstraintSettings settings;
    settings.mForward = localForward;
    settings.mMaxPitchRollAngle = JPH::DegreesToRadians(60.0f);
    if (kind == VehicleKind::tracked) {
        JPH::Ref<JPH::TrackedVehicleControllerSettings> controller = new JPH::TrackedVehicleControllerSettings;
        controller->mEngine.mMaxTorque = 900.0f;
        for (unsigned side = 0; side < 2; ++side) {
            auto& track = controller->mTracks[side];
            track.mDifferentialRatio = 4.0f;
            track.mMaxBrakeTorque = 6000.0f;
            const float x = side == 0 ? -chassisHalfWidth : chassisHalfWidth;
            for (float z : {-1.13f, -0.38f, 0.38f, 1.13f}) {
                JPH::Ref<JPH::WheelSettingsTV> wheel = new JPH::WheelSettingsTV;
                configureWheel(*wheel, x, z);
                wheel->mLongitudinalFriction = 3.0f;
                wheel->mLateralFriction = 0.65f;
                track.mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
                settings.mWheels.push_back(wheel.GetPtr());
            }
            track.mDrivenWheel = track.mWheels.back();
        }
        settings.mController = controller.GetPtr();
    } else {
        JPH::Ref<JPH::WheeledVehicleControllerSettings> controller = new JPH::WheeledVehicleControllerSettings;
        controller->mEngine.mMaxTorque = 560.0f;
        for (unsigned axle = 0; axle < 2; ++axle) {
            const bool front = axle == 0;
            for (float x : {-chassisHalfWidth, chassisHalfWidth}) {
                JPH::Ref<JPH::WheelSettingsWV> wheel = new JPH::WheelSettingsWV;
                configureWheel(*wheel, x, front ? -1.1f : 1.1f);
                wheel->mMaxSteerAngle = front ? JPH::DegreesToRadians(28.0f) : 0.0f;
                wheel->mMaxBrakeTorque = 2000.0f;
                settings.mWheels.push_back(wheel.GetPtr());
            }
            auto& differential = controller->mDifferentials.emplace_back();
            differential.mLeftWheel = static_cast<int>(axle * 2);
            differential.mRightWheel = differential.mLeftWheel + 1;
            differential.mEngineTorqueRatio = 0.5f;
        }
        settings.mController = controller.GetPtr();
    }
    return settings;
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
        physics.RemoveStepListener(vehicle);
        physics.RemoveConstraint(vehicle);
        physics.SetContactListener(nullptr);
    }

    VehicleKind kind;
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    std::optional<JPH::ObjectVsBroadPhaseLayerFilterTable> broadPhaseFilter;
    JPH::TempAllocatorImpl temporary{1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    std::optional<BarrierContact> contact;
    JPH::PhysicsSystem physics;
    JPH::Ref<JPH::VehicleConstraint> vehicle;
    JPH::BodyID chassis;
    JPH::BodyID barrier;
};

VehicleRig::World::World(VehicleKind kind, std::span<const serialization::StaticBox> geometry,
                          Vector3 spawn, std::size_t barrierIndex)
    : kind{kind}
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
    const JPH::RefConst<JPH::Shape> loweredCenter =
        new JPH::OffsetCenterOfMassShape(box.GetPtr(), {0, -0.17f, 0});
    JPH::BodyCreationSettings chassisSettings{
        loweredCenter.GetPtr(), vec3(spawn), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, moving};
    chassisSettings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    chassisSettings.mMassPropertiesOverride.mMass = kind == VehicleKind::tracked ? 2400.0f : 1250.0f;
    chassisSettings.mMotionQuality = JPH::EMotionQuality::LinearCast;
    chassisSettings.mMaxLinearVelocity = 18.0f;
    auto* body = bodies.CreateBody(chassisSettings);
    if (!body) {
        throw std::runtime_error{"Jolt could not create the chassis"};
    }
    chassis = body->GetID();
    bodies.AddBody(chassis, JPH::EActivation::Activate);
    vehicle = new JPH::VehicleConstraint(*body, configureVehicle(kind));
    vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterRay(moving));
    physics.AddConstraint(vehicle);
    physics.AddStepListener(vehicle);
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
    if (!std::isfinite(input.throttle) || std::abs(input.throttle) > 1.0f ||
        !std::isfinite(input.steering) || std::abs(input.steering) > 1.0f ||
        !std::isfinite(input.brake) || input.brake < 0.0f || input.brake > 1.0f) {
        throw std::invalid_argument{"Vehicle driver input is outside the normalized range"};
    }
    auto& world = *world_;
    if (world.kind == VehicleKind::tracked) {
        // Jolt ratios must be nonzero, including at the stationary-track transition.
        const float innerRatio = 1.0f - 2.0f * std::abs(input.steering);
        const float rotatingRatio = std::copysign(std::max(std::abs(innerRatio), 0.01f), innerRatio);
        auto* controller = static_cast<JPH::TrackedVehicleController*>(world.vehicle->GetController());
        controller->SetDriverInput(input.throttle, input.steering < 0 ? rotatingRatio : 1.0f,
                                   input.steering > 0 ? rotatingRatio : 1.0f, input.brake);
    } else {
        auto* controller = static_cast<JPH::WheeledVehicleController*>(world.vehicle->GetController());
        controller->SetDriverInput(input.throttle, input.steering, input.brake, 0.0f);
    }
    if (input.throttle != 0.0f || input.brake != 0.0f) {
        world.physics.GetBodyInterface().ActivateBody(world.chassis);
    }
    world.contact->contacted = false;
    const auto error = world.physics.Update(core::simulationStepSeconds, 1, &world.temporary, &world.jobs);
    if (error != JPH::EPhysicsUpdateError::None) {
        throw std::runtime_error{"Jolt vehicle step exceeded configured physics capacity"};
    }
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
    return static_cast<std::size_t>(
        std::ranges::count_if(world_->vehicle->GetWheels(), [](const auto* wheel) { return wheel->HasContact(); }));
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
