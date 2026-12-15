#pragma once

#include <kinetik/core/time.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kinetik::physics {

enum class VehicleKind { tracked, wheeled };

// Normalized input for one simulation tick. Positive throttle moves forward (-Z).
// Positive steering and turret turn right. Interact is a single action edge.
struct VehicleControl {
    float throttle{};
    float steering{};
    float brake{};
    float turret{};
    bool interact{};

    bool operator==(const VehicleControl&) const = default;
};

[[nodiscard]] constexpr bool validControl(const VehicleControl& control) noexcept
{
    const auto axis = [](float value) { return value >= -1.0f && value <= 1.0f; };
    return axis(control.throttle) && axis(control.steering) && control.brake >= 0.0f &&
           control.brake <= 1.0f && axis(control.turret);
}

// Authoring presets for the existing rigid-body friction coefficient.
// These dimensionless gameplay values do not affect visual materials.
enum class SurfaceProfile { asphalt, concrete, sand, mud, snow, ice, rubble, water };

[[nodiscard]] constexpr float surfaceFriction(SurfaceProfile surface)
{
    switch (surface) {
    case SurfaceProfile::asphalt: return 1.0f;
    case SurfaceProfile::concrete: return 0.9f;
    case SurfaceProfile::sand: return 0.55f;
    case SurfaceProfile::mud: return 0.35f;
    case SurfaceProfile::snow: return 0.25f;
    case SurfaceProfile::ice: return 0.05f;
    case SurfaceProfile::rubble: return 0.7f;
    case SurfaceProfile::water: return 0.15f;
    }
    throw std::invalid_argument{"Unknown vehicle surface profile"};
}

// Distances are in metres in the chassis frame, +Y up and -Z forward.
// The rigid body owns mass and collision dimensions.
struct VehicleTuning {
    VehicleKind kind = VehicleKind::tracked;
    unsigned axles = 4; // One support on each side per axle.
    float wheelRadius = 0.30f;
    float wheelWidth = 0.22f;
    float suspensionMinLength = 0.20f;
    float suspensionMaxLength = 0.48f;
    float suspensionFrequency = 2.0f; // Hz
    float suspensionDamping = 0.65f; // fraction of critical damping
    float engineTorque = 560.0f; // N m
    float brakeTorque = 6000.0f; // N m per track or per wheel
    float maxSteerAngle = 0.0f; // radians at the leading axle
    float grip = 1.0f; // traction multiplier
    float maxSpeed = 10.0f; // m/s
    float turretSpeed = std::numbers::pi_v<float> * 0.5f; // rad/s, visual node only
    float suspensionMountY = -0.16f;
    float trackHalfWidth = 0.78f;
    float wheelbase = 2.26f; // front to rear axle
    float differentialRatio = 4.0f;
    float centerOfMassY = -0.17f;
    float rollingResistance = 0.025f; // fraction of g while coasting
    float maxPitchRollAngle = std::numbers::pi_v<float> / 3.0f;
    float maxYawRate = 1.6f; // rad/s at full tracked steering input

    bool operator==(const VehicleTuning&) const = default;
};

[[nodiscard]] constexpr VehicleTuning vehicleTuning(VehicleKind kind)
{
    VehicleTuning tuning;
    switch (kind) {
    case VehicleKind::tracked:
        break;
    case VehicleKind::wheeled:
        tuning.kind = kind;
        tuning.axles = 2;
        tuning.maxSpeed = 18.0f;
        tuning.brakeTorque = 2000.0f;
        tuning.maxSteerAngle = 28.0f * std::numbers::pi_v<float> / 180.0f;
        tuning.wheelbase = 2.20f;
        tuning.differentialRatio = 3.42f;
        tuning.rollingResistance = 0.015f;
        break;
    default:
        throw std::invalid_argument{"Unknown vehicle kind"};
    }
    return tuning;
}

// Nominal deceleration on asphalt in m/s². Jolt limits braking by actual contact grip.
inline constexpr float trackedDeceleration = 16.0f;
inline constexpr float trackLateralFriction = 2.25f;
inline constexpr float pivotSpeed = 0.65f;

[[nodiscard]] inline bool trackedStopping(const VehicleControl& control, float speed)
{
    return control.throttle == 0 || (speed * control.throttle < 0 && std::abs(speed) >= pivotSpeed);
}

// Tracked steering is the signed yaw demand divided by maxYawRate. Carry it
// across snapshots so replay and the server start the next tick at the same rate.
[[nodiscard]] inline float advanceTrackedSteering(const VehicleTuning& tuning, const VehicleControl& control,
                                                   float speed, float previous,
                                                   float lateralAcceleration = 9.81f * std::sqrt(trackLateralFriction))
{
    const auto magnitude = std::abs(speed);
    const float limit = magnitude > 0 ? std::min(1.0f, lateralAcceleration / (magnitude * tuning.maxYawRate)) : 1.0f;
    // A/D without throttle continues the turn while braking into a pivot.
    const float direction = control.throttle < 0 ? -1.0f : 1.0f;
    const float target = control.brake > 0 || (control.throttle != 0 && trackedStopping(control, speed))
        ? 0.0f : direction * std::clamp(control.steering, -limit, limit);
    // Six steps to full lock, three to unwind. No delay before the first step.
    const auto rate = previous * target < 0 || std::abs(target) < std::abs(previous) ? 20.0f : 10.0f;
    const auto step = rate * core::simulationStepSeconds;
    return previous + std::clamp(target - previous, -step, step);
}

// On an 8x8 the steering axles are five and three half-spacings ahead
// of the centre of the non-steering bogie. Jolt scales these limits by input.
[[nodiscard]] inline float axleSteerLimit(const VehicleTuning& tuning, unsigned axle) noexcept
{
    if (axle == 0) return tuning.maxSteerAngle;
    if (tuning.axles == 4 && axle == 1 && tuning.kind == VehicleKind::wheeled) {
        return std::atan(0.6f * std::tan(tuning.maxSteerAngle));
    }
    return 0.0f;
}

[[nodiscard]] inline float wheeledYawRate(const VehicleTuning& tuning, float steering, float speed)
{
    // Bound lateral acceleration in a tight turn. At zero speed a steering
    // input changes wheel orientation only, in either direction of travel.
    const float turn = speed * std::tan(steering * tuning.maxSteerAngle) / tuning.wheelbase;
    const float limit = 9.81f / std::max(1.0f, std::abs(speed));
    return std::clamp(turn, -limit, limit);
}

// Bounds for the 60 Hz controller. Reject overlapping supports and degenerate
// suspension travel before constructing physics constraints or visual geometry.
[[nodiscard]] constexpr bool validTuning(const VehicleTuning& t) noexcept
{
    constexpr float pi = std::numbers::pi_v<float>;
    const auto within = [](float value, float low, float high) { return value >= low && value <= high; };
    return ((t.kind == VehicleKind::tracked && t.maxSteerAngle == 0.0f) ||
            (t.kind == VehicleKind::wheeled && t.maxSteerAngle > 0.0f && t.maxSteerAngle < pi * 0.5f)) &&
           t.axles >= 2 && t.axles <= 4 &&
           within(t.wheelRadius, 0.05f, 2.0f) && within(t.wheelWidth, 0.02f, 2.0f) &&
           within(t.trackHalfWidth, 0.1f, 5.0f) && t.wheelWidth < 2.0f * t.trackHalfWidth &&
           within(t.wheelbase, 2.0f * t.wheelRadius * static_cast<float>(t.axles - 1), 12.0f) &&
           within(t.suspensionMountY, -3.0f, 3.0f) && within(t.centerOfMassY, -3.0f, 3.0f) &&
           t.suspensionMinLength >= 0.0f && t.suspensionMaxLength <= 3.0f &&
           t.suspensionMaxLength - t.suspensionMinLength >= 0.001f &&
           within(t.suspensionFrequency, 0.1f, 20.0f) && within(t.suspensionDamping, 0.0f, 2.0f) &&
           within(t.engineTorque, 1.0f, 100'000.0f) && within(t.brakeTorque, 1.0f, 100'000.0f) &&
           within(t.differentialRatio, 0.1f, 100.0f) && within(t.grip, 0.0f, 10.0f) &&
           within(t.maxSpeed, 0.1f, 500.0f) && within(t.rollingResistance, 0.0f, 1.0f) &&
           within(t.maxPitchRollAngle, 0.0f, pi) && within(t.turretSpeed, 0.0f, 2.0f * pi) &&
           within(t.maxYawRate, 0.1f, 2.0f * pi);
}

// Axle numbering starts at zero at the front. Requires validated tuning.
[[nodiscard]] constexpr float axlePositionZ(const VehicleTuning& tuning, unsigned axle)
{
    if (tuning.axles < 2 || axle >= tuning.axles) {
        throw std::out_of_range{"Vehicle axle index outside chassis"};
    }
    return tuning.wheelbase * (static_cast<float>(axle) / static_cast<float>(tuning.axles - 1) - 0.5f);
}

// Dynamic presentation state. The chassis transform remains in World. Angles
// are radians in [-pi, pi]. Yaw is positive right and wheel travel positive forward.
struct VehicleState {
    float speed{}; // signed forward speed, m/s
    float steering{}; // normalized yaw demand on tracks, front wheel input otherwise
    float turretYaw{}; // local visual rotation about -Y
    float wheelAngle{}; // left side about -X
    float rightWheelAngle{};
    float suspensionCompression{}; // mean of all supports, [0, 1]
    float surfaceFriction{}; // mean of contacted surfaces, zero while airborne
    unsigned contacts{};

    bool operator==(const VehicleState&) const = default;
};

[[nodiscard]] inline float wrapVehicleAngle(float radians) noexcept
{
    return std::remainder(radians, 2.0f * std::numbers::pi_v<float>);
}

// Advance a local visual node by one fixed tick, independently of chassis sleep.
// The caller supplies a finite angle, validated controls and validated tuning.
[[nodiscard]] inline float advanceTurretYaw(float currentYaw, float input, const VehicleTuning& tuning) noexcept
{
    return wrapVehicleAngle(currentYaw + input * tuning.turretSpeed * core::simulationStepSeconds);
}

} // namespace kinetik::physics
