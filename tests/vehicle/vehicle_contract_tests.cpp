#include <kinetik/physics/vehicle.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kinetik::physics;

constexpr float pi = std::numbers::pi_v<float>;
constexpr auto tracked = vehicleTuning(VehicleKind::tracked);
constexpr auto wheeled = vehicleTuning(VehicleKind::wheeled);

void require(bool ok, const char* message)
{
    if (!ok) {
        throw std::runtime_error{message};
    }
}

template <class Error, class Operation>
void expectError(Operation operation)
{
    try {
        operation();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error{"Accepted an unknown preset or axle"};
}

void controls()
{
    static_assert(validControl({}) && validControl({1, -1, 1, -1, true}) && validControl({-1, 1, 0, 1, false}));
    static_assert(!validControl({0, 0, -0.01f}));
    constexpr std::array axes{&VehicleControl::throttle, &VehicleControl::steering,
                              &VehicleControl::brake, &VehicleControl::turret};
    for (const auto axis : axes) {
        for (const float value : {-1.01f, 1.01f, std::numeric_limits<float>::infinity(),
                                  -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
            VehicleControl control{};
            control.*axis = value;
            require(!validControl(control), "Accepted nonfinite or unbounded control");
        }
    }
}

void geometry()
{
    static_assert(validTuning(tracked) && validTuning(wheeled));
    static_assert(tracked.axles == 4 && wheeled.axles == 2);
    static_assert(axlePositionZ(wheeled, 0) == -1.1f && axlePositionZ(wheeled, 1) == 1.1f);
    for (auto tuning : {tracked, wheeled}) {
        for (unsigned count : {2u, 3u, 4u}) {
            tuning.axles = count;
            require(validTuning(tuning), "Valid axle count rejected");
            for (unsigned i = 0; i < count; ++i) {
                const float z = axlePositionZ(tuning, i);
                const float opposite = axlePositionZ(tuning, count - 1 - i);
                require(std::abs(z + opposite) < 1e-6f, "Axles are asymmetric");
                if (i > 0) {
                    require(z - axlePositionZ(tuning, i - 1) >= 2.0f * tuning.wheelRadius,
                            "Wheel centres overlap or axle order is reversed");
                }
            }
            expectError<std::out_of_range>([&] { static_cast<void>(axlePositionZ(tuning, count)); });
        }
        for (unsigned count : {0u, 1u, 5u, std::numeric_limits<unsigned>::max()}) {
            tuning.axles = count;
            require(!validTuning(tuning), "Unsupported axle count accepted");
        }
    }
    auto tuning = tracked;
    tuning.wheelbase = 1.0f;
    require(!validTuning(tuning), "Overlapping wheels accepted");
    tuning = tracked;
    tuning.suspensionMinLength = tuning.suspensionMaxLength;
    require(!validTuning(tuning), "Zero suspension travel accepted");
    tuning = wheeled;
    tuning.maxSteerAngle = pi * 0.5f;
    require(!validTuning(tuning), "Singular steering angle accepted");
}

void tuningBounds()
{
    constexpr std::array fields{
        &VehicleTuning::wheelRadius, &VehicleTuning::wheelWidth, &VehicleTuning::suspensionMinLength,
        &VehicleTuning::suspensionMaxLength, &VehicleTuning::suspensionFrequency, &VehicleTuning::suspensionDamping,
        &VehicleTuning::engineTorque, &VehicleTuning::brakeTorque, &VehicleTuning::maxSteerAngle,
        &VehicleTuning::grip, &VehicleTuning::maxSpeed, &VehicleTuning::turretSpeed, &VehicleTuning::suspensionMountY,
        &VehicleTuning::trackHalfWidth, &VehicleTuning::wheelbase, &VehicleTuning::differentialRatio,
        &VehicleTuning::centerOfMassY, &VehicleTuning::rollingResistance, &VehicleTuning::maxPitchRollAngle,
        &VehicleTuning::maxYawRate};
    for (const auto field : fields) {
        for (const float value : {-1e20f, 1e20f, std::numeric_limits<float>::quiet_NaN()}) {
            auto tuning = wheeled;
            tuning.*field = value;
            require(!validTuning(tuning), "Invalid tuning field accepted");
        }
    }
    auto unknown = tracked;
    unknown.kind = static_cast<VehicleKind>(42);
    require(!validTuning(unknown), "Unknown locomotion accepted");
    expectError<std::invalid_argument>([&] { static_cast<void>(vehicleTuning(unknown.kind)); });
}

void surfaces()
{
    constexpr std::array profiles{SurfaceProfile::asphalt, SurfaceProfile::concrete, SurfaceProfile::sand,
                                  SurfaceProfile::mud, SurfaceProfile::snow, SurfaceProfile::ice,
                                  SurfaceProfile::rubble, SurfaceProfile::water};
    for (const auto profile : profiles) {
        const float friction = surfaceFriction(profile);
        require(friction > 0 && friction <= 1, "Invalid surface friction preset");
    }
    static_assert(surfaceFriction(SurfaceProfile::ice) < surfaceFriction(SurfaceProfile::snow));
    static_assert(surfaceFriction(SurfaceProfile::sand) < surfaceFriction(SurfaceProfile::asphalt));
    expectError<std::invalid_argument>([] { static_cast<void>(surfaceFriction(static_cast<SurfaceProfile>(42))); });
}

void visualRotation()
{
    VehicleState state;
    for (unsigned tick = 0; tick < 60; ++tick) {
        state.turretYaw = advanceTurretYaw(state.turretYaw, 1.0f, wheeled);
    }
    require(std::abs(state.turretYaw - pi * 0.5f) < 1e-5f, "One second of normalized input changed visual speed");
    require(advanceTurretYaw(state.turretYaw, 0, wheeled) == state.turretYaw, "Neutral input changed yaw");
    const auto right = advanceTurretYaw(pi - 0.01f, 1.0f, tracked);
    const auto left = advanceTurretYaw(-pi + 0.01f, -1.0f, tracked);
    require(right >= -pi && right < -3.0f && left <= pi && left > 3.0f && std::abs(right + left) < 1e-6f,
            "Visual rotation did not wrap symmetrically");
}

} // namespace

int main() try
{
    controls();
    geometry();
    tuningBounds();
    surfaces();
    visualRotation();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
