#include "vehicle_rig.hpp"

#include <kinetik/core/time.hpp>

#include <kinetik/physics/jolt_runtime.hpp>
#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kinetik::test;
using kinetik::serialization::StaticBox;

constexpr std::string_view barrierId = "9d8e3d14-43e0-4a66-bf38-26867592c56d";
constexpr float barrierFaceZ = -35.5f;
constexpr float settleZ = 13.0f;
constexpr std::size_t settleTicks = 90;

float speed(const ChassisState& state)
{
    return std::hypot(state.linearVelocity[0], state.linearVelocity[2]);
}

float horizontalDistance(const Vector3& first, const Vector3& second)
{
    return std::hypot(first[0] - second[0], first[2] - second[2]);
}

float distance(const Vector3& first, const Vector3& second)
{
    return std::hypot(first[0] - second[0], first[1] - second[1], first[2] - second[2]);
}

JPH::Quat orientation(const ChassisState& state)
{
    const auto& rotation = state.rotation;
    return {rotation[0], rotation[1], rotation[2], rotation[3]};
}

float yaw(const ChassisState& state)
{
    const auto heading = orientation(state) * JPH::Vec3{0, 0, -1};
    return std::atan2(heading.GetX(), -heading.GetZ());
}

float tilt(const ChassisState& state)
{
    const auto up = orientation(state) * JPH::Vec3{0, 1, 0};
    return std::acos(std::clamp(up.GetY(), -1.0f, 1.0f));
}

void execute(VehicleRig& rig, DriverInput input, std::size_t ticks)
{
    for (std::size_t tick = 0; tick < ticks; ++tick) {
        rig.step(input);
    }
}

bool testTrackedPivot(std::span<const StaticBox> geometry, std::size_t barrierIndex)
{
    VehicleRig rig{VehicleKind::tracked, geometry, {0, VehicleRig::spawnHeight, settleZ}, barrierIndex};
    execute(rig, {}, settleTicks);
    const auto initial = rig.state();
    float sweptYaw = 0.0f;
    float maximumDrift = 0.0f;
    auto prior = yaw(initial);
    for (std::size_t tick = 0; tick < 120; ++tick) {
        rig.step({0.55f, 1.0f, 0.0f});
        const auto state = rig.state();
        const auto now = yaw(state);
        sweptYaw += std::remainder(now - prior, 2.0f * std::numbers::pi_v<float>);
        maximumDrift = std::max(maximumDrift, horizontalDistance(initial.position, state.position));
        prior = now;
    }
    std::cout << "tracked_pivot ticks=120 throttle=0.55 steering=1"
              << " yaw_rad=" << sweptYaw << " drift_m=" << maximumDrift
              << " contacts=" << rig.suspensionContacts() << '\n';
    return sweptYaw > 0.65f && maximumDrift < 0.45f && rig.suspensionContacts() >= 4;
}

bool testWheeledSteerAndBrake(std::span<const StaticBox> geometry, std::size_t barrierIndex)
{
    VehicleRig rig{VehicleKind::wheeled, geometry, {0, VehicleRig::spawnHeight, settleZ}, barrierIndex};
    execute(rig, {}, settleTicks);
    execute(rig, {0.48f, 0.0f, 0.0f}, 75);
    const auto steeringStart = rig.state();
    execute(rig, {0.38f, 0.65f, 0.0f}, 45);
    const auto brakeStart = rig.state();
    const auto turn = yaw(brakeStart) - yaw(steeringStart);
    const auto speedBefore = speed(brakeStart);
    std::size_t brakingTicks = 0;
    while (brakingTicks < 90 && speed(rig.state()) > 0.20f) {
        rig.step({0.0f, 0.0f, 1.0f});
        ++brakingTicks;
    }
    const auto stopped = rig.state();
    const auto brakeDistance = horizontalDistance(brakeStart.position, stopped.position);
    std::cout << "wheeled_steer_brake accelerate_ticks=75 steer_ticks=45 steering=0.65"
              << " yaw_rad=" << turn << " initial_speed_mps=" << speedBefore
              << " final_speed_mps=" << speed(stopped) << " brake_ticks=" << brakingTicks
              << " brake_distance_m=" << brakeDistance << '\n';
    return turn > 0.20f && speedBefore > 1.2f && speed(stopped) <= 0.20f &&
           brakeDistance > 0.05f && brakeDistance < 8.0f;
}

bool testRange(VehicleKind kind, std::span<const StaticBox> geometry, std::size_t barrierIndex)
{
    VehicleRig rig{kind, geometry, {0, VehicleRig::spawnHeight, 6}, barrierIndex};
    execute(rig, {}, settleTicks);
    const auto resting = rig.state();
    const auto initialHeight = resting.position[1];
    auto peakHeight = initialHeight;
    auto peakTilt = 0.0f;
    auto largestCameraStep = 0.0f;
    auto previousCamera = rig.camera();
    std::size_t flatContacts = 0;
    std::size_t uphillContacts = 0;
    std::size_t downhillContacts = 0;
    bool returnedDownhill = false;
    float impactSpeed = 0.0f;
    std::size_t contactTick = 0;
    constexpr float throttle = 0.42f;
    for (std::size_t tick = 1; tick <= 900; ++tick) {
        const auto before = rig.state();
        rig.step({throttle, 0.0f, 0.0f});
        const auto state = rig.state();
        const auto currentCamera = rig.camera();
        largestCameraStep = std::max(largestCameraStep, distance(currentCamera.eye, previousCamera.eye));
        previousCamera = currentCamera;
        const auto& location = state.position;
        peakHeight = std::max(peakHeight, location[1]);
        peakTilt = std::max(peakTilt, tilt(state));
        if (location[2] < 2.0f && location[2] > -4.0f) {
            flatContacts = std::max(flatContacts, rig.suspensionContacts());
        }
        if (location[2] < -8.0f && location[2] > -12.0f && std::abs(location[0]) < 1.0f) {
            uphillContacts = std::max(uphillContacts, rig.suspensionContacts());
        }
        if (location[2] < -20.0f && location[2] > -24.0f && std::abs(location[0]) < 1.0f) {
            downhillContacts = std::max(downhillContacts, rig.suspensionContacts());
        }
        if (location[2] < -29.0f && std::abs(location[1] - initialHeight) < 0.25f) {
            returnedDownhill = true;
        }
        if (rig.barrierContact()) {
            impactSpeed = speed(before);
            contactTick = tick;
            break;
        }
    }
    execute(rig, {throttle, 0.0f, 0.0f}, 45);
    const auto blocked = rig.state();
    const auto blockedCamera = rig.camera(std::numbers::pi_v<float>);
    rig.setBarrier(false);
    const auto clearCamera = rig.camera(std::numbers::pi_v<float>);
    constexpr float clearDistance = 4.0f;
    for (std::size_t tick = 0; rig.state().position[2] >= barrierFaceZ - clearDistance && tick < 180; ++tick) {
        rig.step({throttle, 0.0f, 0.0f});
    }
    const auto cleared = rig.state();
    const auto clearedContacts = rig.suspensionContacts();
    std::cout << (kind == VehicleKind::tracked ? "tracked" : "wheeled")
              << "_course throttle=" << throttle << " flat_contacts=" << flatContacts
              << " uphill_contacts=" << uphillContacts << " downhill_contacts=" << downhillContacts
              << " rise_m=" << peakHeight - initialHeight << " return_to_floor=" << returnedDownhill
              << " peak_tilt_rad=" << peakTilt << " contact_tick=" << contactTick
              << " impact_speed_mps=" << impactSpeed << " blocked_speed_mps=" << speed(blocked)
              << " blocked_z_m=" << blocked.position[2] << " cleared_z_m=" << cleared.position[2]
              << " cleared_contacts=" << clearedContacts
              << " largest_camera_step_m=" << largestCameraStep
              << " camera_clipped=" << blockedCamera.clipped
              << " camera_clear_after_removal=" << !clearCamera.clipped << '\n';
    return flatContacts >= 2 && uphillContacts >= 2 && downhillContacts >= 2 &&
           peakHeight - initialHeight >= 1.65f && returnedDownhill &&
           peakTilt < 0.8f && contactTick != 0 && impactSpeed > 0.8f && speed(blocked) < 0.35f &&
           blocked.position[2] > barrierFaceZ - 0.12f && blocked.position[2] < barrierFaceZ + 2.2f &&
           cleared.position[2] < barrierFaceZ - clearDistance && clearedContacts >= 2 && largestCameraStep < 0.75f &&
           blockedCamera.clipped && !clearCamera.clipped;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 2) {
        std::cerr << "Usage: kinetik-vehicle-range <Forge artifact.kcol>\n";
        return EXIT_FAILURE;
    }
    try {
        const auto asset = kinetik::serialization::readCollisionAsset(argv[1]);
        const auto barrier = std::ranges::find(asset.boxes, kinetik::core::parseUuid(barrierId), &StaticBox::id);
        if (barrier == asset.boxes.end()) {
            throw std::runtime_error{"Driving range artifact is missing its barrier"};
        }
        const auto barrierIndex = static_cast<std::size_t>(barrier - asset.boxes.begin());
        const kinetik::physics::JoltRuntime runtime;
        std::cout << std::boolalpha << std::fixed << std::setprecision(5)
                  << "range_revision=" << kinetik::serialization::revisionHex(asset.revision)
                  << " dt_s=" << kinetik::core::simulationStepSeconds << " settle_ticks=" << settleTicks << '\n';
        const bool trackedPivot = testTrackedPivot(asset.boxes, barrierIndex);
        const bool wheeledSteering = testWheeledSteerAndBrake(asset.boxes, barrierIndex);
        const bool trackedRange = testRange(VehicleKind::tracked, asset.boxes, barrierIndex);
        const bool wheeledRange = testRange(VehicleKind::wheeled, asset.boxes, barrierIndex);
        const bool passed = trackedPivot && wheeledSteering && trackedRange && wheeledRange;
        std::cout << "tracked_pivot_pass=" << trackedPivot << " wheeled_steer_brake_pass=" << wheeledSteering
                  << " tracked_course_pass=" << trackedRange << " wheeled_course_pass=" << wheeledRange << '\n';
        return passed ? EXIT_SUCCESS : EXIT_FAILURE;
    } catch (const std::exception& error) {
        std::cerr << "Vehicle range: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
