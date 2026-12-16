#include "vehicle_drive.hpp"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/TrackedVehicleController.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kinetik::physics::detail {
namespace {

const JPH::Vec3 forward{0, 0, -1};

// Arcade tyre response. Friction is the only surface signal stored in maps.
// Loose ground builds up between concrete and rubble, then tapers off on
// water and ice where a deeper tread has no purchase.
float looseGround(float friction)
{
    using enum SurfaceProfile;
    const float hard = surfaceFriction(concrete), loose = surfaceFriction(rubble);
    const float wet = surfaceFriction(water), soft = surfaceFriction(snow);
    return std::clamp(std::min((hard - friction) / (hard - loose),
                               (friction - wet) / (soft - wet)), 0.0f, 1.0f);
}

struct Tyres {
    float driveEfficiency;
    float looseGrip;
    float drag; // fraction of supported weight at 10 m/s on rubble
};

constexpr Tyres tyres(unsigned axles)
{
    // Validated wheeled layouts have two, three or four axles.
    if (axles == 2) return {1.0f, 0.63f, 1.10f};
    if (axles == 3) return {0.78f, 0.88f, 0.46f};
    return {0.71f, 1.15f, 0.235f};
}

void applyTerrainDrag(JPH::VehicleConstraint& vehicle, const JPH::PhysicsStepListenerContext& context,
                      const VehicleTuning& tuning)
{
    auto& body = *vehicle.GetVehicleBody();
    auto& system = *context.mPhysicsSystem;
    const float load = system.GetGravity().Length() /
        (body.GetMotionProperties()->GetInverseMass() * static_cast<float>(vehicle.GetWheels().size()));
    for (auto* wheel : vehicle.GetWheels()) {
        if (!wheel->HasContact()) continue;
        const auto friction = system.GetBodyInterfaceNoLock().GetFriction(wheel->GetContactBodyID());
        const float loose = looseGround(friction);
        if (loose == 0) continue;
        // Resist rolling relative to the ground, not free wheel spin. Apply
        // torque before Jolt solves tyre impulses, never clamp chassis velocity.
        const auto relative = body.GetPointVelocity(wheel->GetContactPosition()) - wheel->GetContactPointVelocity();
        const float speed = relative.Dot(wheel->GetContactLongitudinal());
        const float softness = surfaceFriction(SurfaceProfile::rubble) /
            std::max(friction, surfaceFriction(SurfaceProfile::mud));
        const float resistance = loose * tyres(tuning.axles).drag * softness * (0.1f + 0.009f * speed * speed);
        const float torque = load * tuning.wheelRadius * std::min(resistance, 1.6f);
        auto& tyre = static_cast<JPH::WheelWV&>(*wheel);
        const float delta = torque * context.mDeltaTime / tyre.GetSettings()->mInertia;
        const float omega = tyre.GetAngularVelocity();
        tyre.SetAngularVelocity(omega - std::clamp(omega, -delta, delta));
    }
}

void configureWheel(JPH::WheelSettings& wheel, const VehicleTuning& tuning, unsigned axle, bool left)
{
    wheel.mPosition = {left ? -tuning.trackHalfWidth : tuning.trackHalfWidth,
                       tuning.suspensionMountY, axlePositionZ(tuning, axle)};
    wheel.mWheelForward = forward;
    wheel.mRadius = tuning.wheelRadius;
    wheel.mWidth = tuning.wheelWidth;
    wheel.mSuspensionMinLength = tuning.suspensionMinLength;
    wheel.mSuspensionMaxLength = tuning.suspensionMaxLength;
    wheel.mSuspensionSpring.mFrequency = tuning.suspensionFrequency;
    wheel.mSuspensionSpring.mDamping = tuning.suspensionDamping;
    // Keep the traction lever short so tight turns do not unload one side.
    wheel.mEnableSuspensionForcePoint = true;
    wheel.mSuspensionForcePoint = wheel.mPosition + wheel.mSuspensionDirection *
        (0.5f * tuning.suspensionMinLength);
}

JPH::VehicleConstraintSettings configureVehicle(const VehicleTuning& tuning)
{
    JPH::VehicleConstraintSettings settings;
    settings.mForward = forward;
    settings.mMaxPitchRollAngle = tuning.maxPitchRollAngle;
    settings.mWheels.reserve(2 * tuning.axles);
    if (tuning.kind == VehicleKind::tracked) {
        JPH::Ref<JPH::TrackedVehicleControllerSettings> controller = new JPH::TrackedVehicleControllerSettings;
        controller->mEngine.mMaxTorque = tuning.engineTorque;
        // Direction changes should be limited by grip, not a simulated gear-change pause.
        controller->mTransmission.mGearRatios = {1.78f};
        controller->mTransmission.mReverseGearRatios = {-1.78f};
        controller->mTransmission.mSwitchTime = 0;
        controller->mTransmission.mClutchReleaseTime = 0;
        controller->mTransmission.mSwitchLatency = 0;
        for (unsigned side = 0; side < 2; ++side) {
            auto& track = controller->mTracks[side];
            track.mDifferentialRatio = tuning.differentialRatio;
            track.mMaxBrakeTorque = tuning.brakeTorque;
            for (unsigned axle = 0; axle < tuning.axles; ++axle) {
                JPH::Ref<JPH::WheelSettingsTV> wheel = new JPH::WheelSettingsTV;
                configureWheel(*wheel, tuning, axle, side == 0);
                wheel->mLongitudinalFriction = 3.0f;
                wheel->mLateralFriction = trackLateralFriction;
                track.mWheels.push_back(static_cast<JPH::uint>(settings.mWheels.size()));
                settings.mWheels.push_back(wheel.GetPtr());
            }
            track.mDrivenWheel = track.mWheels.back();
        }
        settings.mController = controller.GetPtr();
    } else {
        JPH::Ref<JPH::WheeledVehicleControllerSettings> controller = new JPH::WheeledVehicleControllerSettings;
        controller->mEngine.mMaxTorque = tuning.engineTorque * tyres(tuning.axles).driveEfficiency;
        for (unsigned axle = 0; axle < tuning.axles; ++axle) {
            for (bool left : {true, false}) {
                JPH::Ref<JPH::WheelSettingsWV> wheel = new JPH::WheelSettingsWV;
                configureWheel(*wheel, tuning, axle, left);
                wheel->mMaxSteerAngle = axleSteerLimit(tuning, axle);
                wheel->mMaxBrakeTorque = tuning.brakeTorque;
                settings.mWheels.push_back(wheel.GetPtr());
            }
            auto& differential = controller->mDifferentials.emplace_back();
            differential.mLeftWheel = static_cast<int>(axle * 2);
            differential.mRightWheel = differential.mLeftWheel + 1;
            differential.mDifferentialRatio = tuning.differentialRatio;
            differential.mEngineTorqueRatio = 1.0f / static_cast<float>(tuning.axles);
        }
        settings.mController = controller.GetPtr();
    }
    return settings;
}

} // namespace

VehicleDrive::VehicleDrive(JPH::PhysicsSystem& system, JPH::BodyID chassis, const VehicleTuning& tuning)
    : system_{system}, chassis_{chassis}, tuning_{tuning}
{
    auto& bodies = system_.GetBodyInterface();
    const auto shape = bodies.GetShape(chassis_);
    const JPH::RefConst<JPH::Shape> offset =
        new JPH::OffsetCenterOfMassShape(shape.GetPtr(), {0, tuning.centerOfMassY, 0});
    {
        const JPH::BodyLockWrite lock{system_.GetBodyLockInterface(), chassis_};
        if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) {
            throw std::invalid_argument{"Vehicle requires a live dynamic chassis"};
        }
        auto& body = lock.GetBody();
        vehicle_ = createConstraint(body);
        // Recalculate inertia about the shifted centre while keeping the authored mass.
        auto* motion = body.GetMotionProperties();
        auto mass = offset->GetMassProperties();
        mass.ScaleToMass(1.0f / motion->GetInverseMass());
        motion->SetMassProperties(motion->GetAllowedDOFs(), mass);
        motion->SetMaxLinearVelocity(tuning.maxSpeed);
    }
    bodies.SetShape(chassis_, offset.GetPtr(), false, JPH::EActivation::Activate);
    bodies.SetMotionQuality(chassis_, JPH::EMotionQuality::LinearCast);
    system_.AddConstraint(vehicle_);
    system_.AddStepListener(vehicle_);
}

JPH::Ref<JPH::VehicleConstraint> VehicleDrive::createConstraint(JPH::Body& body)
{
    JPH::Ref<JPH::VehicleConstraint> vehicle = new JPH::VehicleConstraint(body, configureVehicle(tuning_));
    vehicle->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterRay(body.GetObjectLayer()));
    // Preserve Jolt's slip curves and geometric mean with the contacted surface.
    vehicle->SetCombineFriction([this](JPH::uint, float& longitudinal, float& lateral,
                                        const JPH::Body& surface, const JPH::SubShapeID&) {
        const float friction = surface.GetFriction();
        float grip = tuning_.grip;
        if (tuning_.kind == VehicleKind::wheeled) {
            grip *= std::lerp(1.0f, tyres(tuning_.axles).looseGrip, looseGround(friction));
        }
        longitudinal = grip * JPH::Sqrt(longitudinal * friction);
        lateral = grip * JPH::Sqrt(lateral * friction);
        // A skid-steer turn requires the front and rear supports to slide sideways.
        if (releasingSide_) {
            lateral *= 0.1f;
        } else if (pivoting_) {
            lateral *= 0.05f * std::abs(state_.steering);
        }
    });
    vehicle->SetPostStepCallback([this](JPH::VehicleConstraint& activeVehicle, const auto& context) {
        if (tuning_.kind == VehicleKind::tracked) {
            // Limit differential tread speed after torque application, before tire impulses.
            auto& tracks = static_cast<JPH::TrackedVehicleController*>(activeVehicle.GetController())->GetTracks();
            const auto limit = trackDelta_ / tuning_.wheelRadius;
            const auto mean = 0.5f * (tracks[0].mAngularVelocity + tracks[1].mAngularVelocity);
            const auto delta = std::clamp(0.5f * (tracks[0].mAngularVelocity - tracks[1].mAngularVelocity),
                                          -limit, limit);
            tracks[0].mAngularVelocity = mean + delta;
            tracks[1].mAngularVelocity = mean - delta;
            if (state_.steering != 0 || input_.steering != 0) {
                assistYaw(state_.steering * tuning_.maxYawRate, 24.0f);
            }
        } else {
            applyTerrainDrag(activeVehicle, context, tuning_);
            if (input_.steering != 0 && std::abs(state_.speed) > 0.05f) {
                // Correct axle scrub and rear slip toward the rolling turn radius.
                assistYaw(wheeledYawRate(tuning_, input_.steering, state_.speed), 12.0f);
            }
        }
    });
    return vehicle;
}

VehicleDrive::~VehicleDrive()
{
    system_.RemoveStepListener(vehicle_);
    system_.RemoveConstraint(vehicle_);
}

void VehicleDrive::respawn(JPH::RVec3Arg position, JPH::QuatArg rotation)
{
    JPH::Ref<JPH::VehicleConstraint> fresh;
    {
        const JPH::BodyLockWrite lock{system_.GetBodyLockInterface(), chassis_};
        if (!lock.Succeeded()) {
            throw std::runtime_error{"Missing vehicle chassis"};
        }
        auto& body = lock.GetBody();
        // Rebuild the controller and wheels together to discard cached
        // suspension contacts, engine state and all solver warm starts.
        fresh = createConstraint(body);
        body.ResetMotion();
    }
    system_.RemoveStepListener(vehicle_);
    system_.RemoveConstraint(vehicle_);
    vehicle_ = std::move(fresh);
    system_.AddConstraint(vehicle_);
    system_.AddStepListener(vehicle_);
    auto& bodies = system_.GetBodyInterface();
    bodies.InvalidateContactCache(chassis_);
    bodies.SetPositionAndRotation(chassis_, position, rotation, JPH::EActivation::Activate);
    input_ = {};
    state_ = {};
    trackDelta_ = 0;
    pivoting_ = wallLeft_ = wallRight_ = releasingSide_ = false;
}

bool VehicleDrive::control(VehicleControl input) noexcept
{
    if (!validControl(input)) {
        return false;
    }
    input_ = input;
    return true;
}

// Bound the angular acceleration (rad/s²) by the supported fraction and grip.
// Only the local yaw component changes, before the solver handles wall contacts.
void VehicleDrive::assistYaw(float target, float acceleration)
{
    const auto& wheels = vehicle_->GetWheels();
    const auto supported = std::ranges::count_if(wheels, [](const auto* wheel) { return wheel->HasContact(); });
    if (!supported || state_.surfaceFriction == 0) {
        return;
    }
    auto& body = *vehicle_->GetVehicleBody();
    const auto axis = body.GetRotation() * -JPH::Vec3::sAxisY();
    const auto angular = body.GetAngularVelocity();
    const auto error = target - angular.Dot(axis);
    const float fraction = static_cast<float>(supported) / static_cast<float>(wheels.size());
    const float step = acceleration * core::simulationStepSeconds * fraction *
                       tuning_.grip * std::sqrt(state_.surfaceFriction);
    body.SetAngularVelocityClamped(angular + axis * std::clamp(error, -step, step));
}

bool VehicleDrive::sideContact(float outwardX) noexcept
{
    if (std::abs(outwardX) < 0.7f) {
        return false;
    }
    (outwardX > 0 ? wallLeft_ : wallRight_) = true;
    return input_.steering * outwardX > 0 && input_.throttle != 0;
}

void VehicleDrive::beforeStep()
{
    auto& bodies = system_.GetBodyInterface();
    const bool tracked = tuning_.kind == VehicleKind::tracked;
    releasingSide_ = input_.throttle != 0 &&
        ((input_.steering > 0 && wallLeft_) || (input_.steering < 0 && wallRight_));
    wallLeft_ = wallRight_ = false;
    auto throttle = input_.throttle * (1.0f - input_.brake);
    if (tracked) {
        const auto speed = std::abs(state_.speed);
        const auto lateralAcceleration = system_.GetGravity().Length() * tuning_.grip *
                                         JPH::Sqrt(trackLateralFriction * state_.surfaceFriction);
        state_.steering = advanceTrackedSteering(tuning_, input_, state_.speed, state_.steering, lateralAcceleration);
        const float yaw = state_.steering * tuning_.maxYawRate;
        pivoting_ = input_.throttle == 0 && yaw != 0 && speed < tuning_.trackHalfWidth * tuning_.maxYawRate && input_.brake == 0;
        const auto delta = tuning_.trackHalfWidth * std::abs(yaw);
        trackDelta_ = pivoting_ ? delta : std::min(delta, 0.9f * speed);
        const bool stopping = !pivoting_ && trackedStopping(input_, state_.speed);
        if (pivoting_) {
            throttle = std::abs(state_.steering);
        } else if (stopping) {
            throttle = 0;
            trackDelta_ = 0;
        }
        // Only counter-rotate at rest. Jolt cancels common track velocity for opposite ratios.
        const float ratio = pivoting_ ? -1.0f : trackDelta_ > 0 ? (speed - trackDelta_) / (speed + trackDelta_) : 1.0f;
        auto* controller = static_cast<JPH::TrackedVehicleController*>(vehicle_->GetController());
        const float side = throttle < 0 ? -yaw : yaw;
        controller->SetDriverInput(throttle, side < 0 ? ratio : 1.0f,
                                   side > 0 ? ratio : 1.0f, stopping ? 1.0f : input_.brake);
    } else {
        auto* controller = static_cast<JPH::WheeledVehicleController*>(vehicle_->GetController());
        controller->SetDriverInput(throttle, input_.steering, input_.brake, 0.0f);
    }
    // A sleeping chassis may sit above a removed support outside its collision bounds.
    if (!bodies.IsActive(chassis_) && (throttle != 0 || input_.brake != 0 ||
        std::ranges::any_of(vehicle_->GetWheels(), [&](const auto* wheel) {
            return wheel->HasContact() && !bodies.IsAdded(wheel->GetContactBodyID());
        }))) {
        bodies.ActivateBody(chassis_);
    }
    if (!tracked) {
        state_.steering = input_.steering;
    }
    state_.turretYaw = advanceTurretYaw(state_.turretYaw, input_.turret, tuning_);
}

void VehicleDrive::afterStep()
{
    auto& bodies = system_.GetBodyInterface();
    const auto& wheels = vehicle_->GetWheels();
    const auto right = tuning_.kind == VehicleKind::tracked ? tuning_.axles : 1u;
    state_.wheelAngle = wrapVehicleAngle(wheels[0]->GetRotationAngle());
    state_.rightWheelAngle = wrapVehicleAngle(wheels[right]->GetRotationAngle());
    state_.contacts = 0;
    state_.surfaceFriction = 0;
    state_.suspensionCompression = 0;
    const auto travel = tuning_.suspensionMaxLength - tuning_.suspensionMinLength;
    for (const auto* wheel : wheels) {
        if (wheel->HasContact()) {
            ++state_.contacts;
            state_.surfaceFriction += bodies.GetFriction(wheel->GetContactBodyID());
            const float compression = (tuning_.suspensionMaxLength - wheel->GetSuspensionLength()) / travel;
            state_.suspensionCompression += std::clamp(compression, 0.0f, 1.0f);
        }
    }
    state_.suspensionCompression /= static_cast<float>(wheels.size());
    const auto heading = bodies.GetRotation(chassis_) * forward;
    state_.speed = bodies.GetLinearVelocity(chassis_).Dot(heading);
    if (state_.contacts) {
        state_.surfaceFriction /= static_cast<float>(state_.contacts);
        if (tuning_.kind == VehicleKind::wheeled && input_.throttle == 0 && input_.brake == 0 &&
            bodies.IsActive(chassis_)) {
            const auto resistance = std::min(tuning_.rollingResistance, state_.surfaceFriction);
            const auto delta = resistance * system_.GetGravity().Length() * core::simulationStepSeconds;
            const auto loss = std::clamp(state_.speed, -delta, delta);
            bodies.AddLinearVelocity(chassis_, -loss * heading);
            state_.speed -= loss;
        }
    }
    input_ = {};
}

} // namespace kinetik::physics::detail
