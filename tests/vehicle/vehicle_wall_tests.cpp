#include "vehicle_test_scene.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

using namespace kinetik::physics;
using namespace kinetik::physics::test;

constexpr float initialGap = 0.001f;
constexpr float wallFace = chassisExtents[0] + initialGap;

// Project the oriented chassis onto the wall normal, including pitch and roll.
// These extents use Jolt's full convex radius. The rounded edge contributes
// one radius along the normal, independent of the chassis rotation.
double clearance(const SimulationWorld& simulation, Uuid id, float away)
{
    const auto& scene = simulation.world();
    const auto matrix = scene.worldMatrix(scene.find(id).value()).value();
    constexpr auto radius = JPH::cDefaultConvexRadius;
    static_assert(2 * radius < std::ranges::min(chassisExtents));
    double extent = radius;
    for (std::size_t axis = 0; axis < chassisExtents.size(); ++axis) {
        extent += std::abs(matrix[4 * axis]) * (chassisExtents[axis] - radius);
    }
    return wallFace + away * matrix[12] - extent;
}

bool escape(const JoltRuntime& runtime, VehicleTuning tuning, float away, float throttle)
{
    World source;
    ground(source);
    const auto id = tuning.kind == VehicleKind::tracked ? trackedId : wheeledId;
    chassis(source, id, tuning.kind);
    constexpr float halfDepth = 0.5f;
    box(source, wallId, {-away * (wallFace + halfDepth), 2, 0}, {halfDepth, 2, 50}, {});
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(id, tuning), "Could not attach vehicle beside wall");
    drive(simulation, id, {.brake = 1}, 60);
    const auto start = pose(simulation, id);
    double gap = clearance(simulation, id, away);
    require(std::abs(gap - initialGap) < 0.0001 && std::abs(simulation.vehicleState(id)->speed) < 0.01f,
            "Chassis must start stationary and parallel to the wall at 1 mm clearance");
    double minGap = gap;
    float yaw = heading(start);
    float turn = 0;
    float travel = 0;
    float earlyLateral = 0;
    for (unsigned tick = 0; tick < 120; ++tick) {
        drive(simulation, id, {.throttle = throttle, .steering = away}, 1);
        // After a half turn the original forward axis points backwards.
        const auto state = simulation.vehicleState(id).value();
        travel += state.speed * throttle * kinetik::core::simulationStepSeconds;
        gap = clearance(simulation, id, away);
        require(std::isfinite(gap), "Invalid chassis pose alongside wall");
        minGap = std::min(minGap, gap);
        const float current = heading(pose(simulation, id));
        turn += wrapVehicleAngle(current - yaw);
        yaw = current;
        if (tick == 60) {
            earlyLateral = away * (pose(simulation, id).position[0] - start.position[0]);
        }
    }
    const auto finish = pose(simulation, id);
    const float lateral = away * (finish.position[0] - start.position[0]);
    const auto state = simulation.vehicleState(id).value();
    const bool pivot = throttle == 0;
    const float signedTurn = away * (pivot ? 1.0f : throttle) * turn;
    const bool passed = minGap >= -JPH::PhysicsSettings{}.mPenetrationSlop &&
        earlyLateral > 0.1f && signedTurn > 0.5f && lateral > 0.5f && gap > 0.05 && state.contacts >= tuning.axles &&
        (pivot ? std::abs(state.speed) < 0.5f : travel > 1.0f && state.speed * throttle > 0.5f);
    std::cout << "tracked=" << (id == trackedId) << " wall=" << (away > 0 ? "left" : "right")
              << " axles=" << tuning.axles << " early_lateral=" << earlyLateral
              << " throttle=" << throttle << " yaw=" << turn << " lateral_m=" << lateral
              << " travel_m=" << travel << " min_gap_m=" << minGap << " gap_m=" << gap
              << " speed=" << state.speed << " supports=" << state.contacts << " pass=" << passed << '\n';
    return passed;
}

} // namespace

int main() try
{
    const JoltRuntime runtime;
    bool passed = true;
    for (const float away : {1.0f, -1.0f}) {
        for (const float throttle : {1.0f, -1.0f}) {
            passed &= escape(runtime, tracked, away, throttle);
            for (unsigned axles : {2u, 3u, 4u}) {
                auto tuning = wheeled;
                tuning.axles = axles;
                passed &= escape(runtime, tuning, away, throttle);
            }
        }
        passed &= escape(runtime, tracked, away, 0);
    }
    require(passed, "A vehicle failed to steer away from a side wall without penetrating it");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
