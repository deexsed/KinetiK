#include "vehicle_test_scene.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <string_view>

namespace {

using namespace kinetik::physics;
using namespace kinetik::physics::test;
using namespace kinetik::world;

void sharedPassage(const JoltRuntime& runtime)
{
    World source;
    ground(source);
    const auto wall = box(source, wallId, {0, 2, -8}, {15, 2, 0.5f}, {});
    source.setDestructibleSegment(wall, DestructibleSegment{}).value();
    chassis(source, trackedId, tracked.kind, -4);
    chassis(source, wheeledId, wheeled.kind, 4);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked) && simulation.attachVehicle(wheeledId, wheeled),
            "Could not attach both vehicle kinds in one world");
    const auto advance = [&](float throttle, unsigned ticks) {
        for (unsigned tick = 0; tick < ticks; ++tick) {
            require(simulation.controlVehicle(trackedId, {throttle}) &&
                    simulation.controlVehicle(wheeledId, {throttle}), "Shared controls failed");
            simulation.step();
        }
    };
    advance(0, 90);
    advance(0.5f, 240);
    for (const auto& id : {trackedId, wheeledId}) {
        const auto z = pose(simulation, id).position[2];
        std::cout << "blocked_z=" << z << " speed=" << simulation.vehicleState(id).value().speed << '\n';
        require(z > -6.25f && z < -5.5f && std::abs(simulation.vehicleState(id).value().speed) < 0.5f,
                "Vehicle did not stop against the intact wall");
    }
    require(simulation.queueDamage(wallId, 100), "Destruction request failed");
    advance(0.5f, 1);
    require(simulation.segmentChanges().size() == 1 && !simulation.segmentChanges()[0].remaining.health &&
            !simulation.world().boxCollider(simulation.world().find(wallId).value()).value(),
            "Barrier destruction did not remove the collision body");
    advance(0.5f, 180);
    for (const auto& id : {trackedId, wheeledId}) {
        const auto z = pose(simulation, id).position[2];
        const auto state = simulation.vehicleState(id).value();
        std::cout << "cleared_z=" << z << " speed=" << state.speed << " contacts=" << state.contacts << '\n';
        require(z < -10.5f && state.speed > 1.0f && state.contacts >= 2,
                "Vehicle lost traction or remained blocked after wall removal");
    }
    require(source.destructibleSegment(wall).value().has_value(), "Simulation mutated the source map");
}

bool launchStability(const JoltRuntime& runtime, unsigned parkedTicks, float throttle, bool gaps)
{
    World source;
    ground(source, SurfaceProfile::asphalt);
    chassis(source, trackedId, tracked.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Failed to attach launch test chassis");
    drive(simulation, trackedId, {.brake = 1}, parkedTicks);
    const auto start = pose(simulation, trackedId).position;
    float minY = start[1], maxY = start[1];
    float minPitch = 0, maxPitch = 0;
    unsigned minSupports = 2 * tracked.axles;
    unsigned lostSupportTicks = 0;
    // An empty input queue supplies a neutral command for one server tick.
    // Include gaps during initial torque application as well as steady travel.
    constexpr std::array missingTicks{2u, 7u, 19u, 42u, 73u, 104u};
    for (unsigned tick = 1; tick <= 120; ++tick) {
        const bool missing = gaps && std::ranges::contains(missingTicks, tick);
        drive(simulation, trackedId, {missing ? 0.0f : throttle}, 1);
        const auto current = pose(simulation, trackedId);
        const auto& [x, y, z, w] = current.rotation;
        // The Y component of rotated local -Z is positive when the nose lifts.
        const float pitch = std::asin(std::clamp(2.0f * (x * w - y * z), -1.0f, 1.0f));
        minPitch = std::min(minPitch, pitch);
        maxPitch = std::max(maxPitch, pitch);
        minY = std::min(minY, current.position[1]);
        maxY = std::max(maxY, current.position[1]);
        const auto supports = simulation.vehicleState(trackedId).value().contacts;
        minSupports = std::min(minSupports, supports);
        if (supports < 2 * tracked.axles) {
            ++lostSupportTicks;
        }
    }
    constexpr float degrees = 180.0f / std::numbers::pi_v<float>;
    const auto distance = start[2] - pose(simulation, trackedId).position[2];
    std::cout << "launch_brake_ticks=" << parkedTicks << " throttle=" << throttle
              << " skipped_ticks=" << (gaps ? missingTicks.size() : 0)
              << " forward_m=" << distance << " min_y=" << minY << " max_y=" << maxY
              << " min_pitch_deg=" << minPitch * degrees << " max_pitch_deg=" << maxPitch * degrees
              << " min_supports=" << minSupports << " lost_support_ticks=" << lostSupportTicks << '\n';
    // On flat ground the chassis must accelerate without lifting either end.
    return distance > 5.25f && maxY - minY < 0.05f && std::max(maxPitch, -minPitch) * degrees < 3.0f &&
           minSupports == 2 * tracked.axles;
}

void trackedLaunches(const JoltRuntime& runtime)
{
    bool stable = true;
    for (unsigned parkedTicks : {0u, 180u}) {
        for (float throttle : {0.5f, 1.0f}) {
            for (bool gaps : {false, true}) {
                stable &= launchStability(runtime, parkedTicks, throttle, gaps);
            }
        }
    }
    require(stable, "Tracked launch rocked or unloaded suspension on flat asphalt");
}

void fullThrottleImpact(const JoltRuntime& runtime)
{
    // Fleet test lane, translated to the chassis origin. Reproduce W+E for
    // 800 ms, W for another second, then brake for 400 ms against the wall.
    World source;
    ground(source);
    chassis(source, trackedId, tracked.kind);
    const auto wall = box(source, wallId, {0, 1, -7}, {2.475f, 1, 0.25f}, {});
    source.setDestructibleSegment(wall, DestructibleSegment{}).value();
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Failed to attach fleet chassis");
    drive(simulation, trackedId, {.brake = 1}, 180);
    bool touched = false;
    float minUp = 1;
    for (unsigned tick = 0; tick < 132; ++tick) {
        VehicleControl input{};
        input.throttle = tick < 108 ? 1.0f : 0.0f;
        input.turret = tick < 48 ? 1.0f : 0.0f;
        input.brake = tick >= 108 ? 1.0f : 0.0f;
        drive(simulation, trackedId, input, 1);
        for (const auto& contact : simulation.contacts()) {
            touched |= contact.first == wallId && contact.second == trackedId && contact.phase == ContactPhase::begin;
        }
        const auto rotation = pose(simulation, trackedId).rotation;
        const float up = 1 - 2 * (rotation[0] * rotation[0] + rotation[2] * rotation[2]);
        minUp = std::min(minUp, up);
    }
    const auto stopped = pose(simulation, trackedId);
    const auto state = simulation.vehicleState(trackedId).value();
    std::cout << "full_throttle_impact=" << touched << " min_up=" << minUp << " height=" << stopped.position[1]
              << " stopped_z=" << stopped.position[2] << " supports=" << state.contacts << '\n';
    require(touched && minUp > std::cos(tracked.maxPitchRollAngle) - 0.01f && state.contacts >= 4 &&
            stopped.position[1] < 1.1f && std::abs(stopped.position[2] + 5.25f) < 0.25f,
            "Full throttle impact left the chassis tilted or out of reach of the wall");
}

void stationaryWheels(const JoltRuntime& runtime)
{
    for (unsigned axles : {2u, 3u, 4u}) {
        auto tuning = wheeled;
        tuning.axles = axles;
        World source;
        ground(source);
        chassis(source, wheeledId, tuning.kind);
        SimulationWorld simulation{runtime, source};
        require(simulation.attachVehicle(wheeledId, tuning), "Could not attach wheeled chassis");
        drive(simulation, wheeledId, {}, 90);
        const auto start = pose(simulation, wheeledId);
        for (float steering : {-1.0f, 1.0f, 0.0f}) {
            for (unsigned tick = 0; tick < 60; ++tick) {
                drive(simulation, wheeledId, {.steering = steering}, 1);
                const auto current = pose(simulation, wheeledId);
                require(simulation.vehicleState(wheeledId)->steering == steering &&
                        std::abs(wrapVehicleAngle(heading(current) - heading(start))) < 0.0001f &&
                        std::hypot(current.position[0] - start.position[0], current.position[2] - start.position[2]) < 0.001f,
                        "Steering must turn the front wheels without pivoting the stationary chassis");
            }
        }
    }
}

void steeringAndBraking(const JoltRuntime& runtime, unsigned axles)
{
    auto tuning = wheeled;
    tuning.axles = axles;
    World source;
    ground(source);
    chassis(source, wheeledId, wheeled.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(wheeledId, tuning), "Could not attach wheeled chassis");
    drive(simulation, wheeledId, {}, 90);
    drive(simulation, wheeledId, {0.48f}, 75);
    const auto before = pose(simulation, wheeledId);
    drive(simulation, wheeledId, {0.38f, 0.65f}, 45);
    const auto after = pose(simulation, wheeledId);
    const auto moving = simulation.vehicleState(wheeledId).value();
    const auto turn = wrapVehicleAngle(heading(after) - heading(before));
    drive(simulation, wheeledId, {.brake = 1}, 90);
    const auto stopped = pose(simulation, wheeledId);
    const float distance = std::hypot(after.position[0] - stopped.position[0], after.position[2] - stopped.position[2]);
    std::cout << "wheeled_turn=" << turn << " initial_speed=" << moving.speed << " braking_m=" << distance << '\n';
    require(before.position[2] < -0.5f && turn > 0.2f && moving.steering > 0 && moving.speed > 1.2f,
            "Positive steering did not turn right while driving forward");
    require(distance > 0.05f && distance < 8 &&
            std::abs(simulation.vehicleState(wheeledId).value().speed) <= 0.2f, "Brakes failed to stop the chassis");
}

void pivot(const JoltRuntime& runtime, float steering)
{
    World source;
    ground(source);
    chassis(source, trackedId, tracked.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
    drive(simulation, trackedId, {}, 90);
    const auto start = pose(simulation, trackedId);
    auto previous = simulation.vehicleState(trackedId).value();
    float priorYaw = heading(start);
    float turn = 0, left = 0, right = 0;
    float finalRate = 0, secondTurn = 0, drift = 0;
    for (unsigned i = 0; i < 120; ++i) {
        drive(simulation, trackedId, {.steering = steering}, 1);
        const auto state = simulation.vehicleState(trackedId).value();
        const auto poseNow = pose(simulation, trackedId);
        left += wrapVehicleAngle(state.wheelAngle - previous.wheelAngle);
        right += wrapVehicleAngle(state.rightWheelAngle - previous.rightWheelAngle);
        const auto yaw = heading(poseNow);
        const auto delta = wrapVehicleAngle(yaw - priorYaw);
        turn += delta;
        if (i >= 60) {
            secondTurn += delta;
        }
        finalRate = delta / kinetik::core::simulationStepSeconds;
        priorYaw = yaw;
        previous = state;
        const float distance = std::hypot(poseNow.position[0] - start.position[0], poseNow.position[2] - start.position[2]);
        drift = std::max(drift, distance);
    }
    const auto meanRate = secondTurn / (60.0f * kinetik::core::simulationStepSeconds);
    std::cout << "pivot=" << steering << " tracked_turn=" << turn
              << " left=" << left << " right=" << right << " drift=" << drift
              << " mean_rad_s=" << meanRate << " final_rad_s=" << finalRate << '\n';
    require(drift < 0.45f, "Tracked pivot drifted across the ground");
    require(turn * steering > 0 && left * steering > 0 && right * steering < 0 && previous.contacts >= 4,
            "Tracked pivot did not rotate both sides in opposite directions");
    const auto expected = steering * tracked.maxYawRate;
    require(std::abs(meanRate - expected) <= 0.15f * std::abs(expected) &&
            std::abs(finalRate - expected) <= 0.20f * std::abs(expected),
            "Stationary steering did not produce the requested proportional turn rate");
}

void steeringResponse(const JoltRuntime& runtime)
{
    for (const auto throttle : {0.0f, 1.0f, -1.0f}) {
        World source;
        ground(source);
        chassis(source, trackedId, tracked.kind);
        SimulationWorld simulation{runtime, source};
        require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
        drive(simulation, trackedId, {}, 90);
        drive(simulation, trackedId, {throttle}, 75);
        float prior = heading(pose(simulation, trackedId));
        for (const float key : {1.0f, -1.0f, 0.0f}) {
            std::cout << "response throttle=" << throttle << " key=" << key;
            for (unsigned frame = 1; frame <= 60; ++frame) {
                drive(simulation, trackedId, {throttle, key}, 1);
                const auto yaw = heading(pose(simulation, trackedId));
                const float rate = wrapVehicleAngle(yaw - prior) / kinetik::core::simulationStepSeconds;
                prior = yaw;
                const auto signedRate = throttle < 0 ? -rate : rate;
                if (frame == 1 && key == 1) {
                    require(signedRate > 0.05f && signedRate < 0.4f, "First steering step jerked or stalled");
                }
                if (frame >= 10) {
                    require(key == 0 ? std::abs(rate) < 0.04f : key * signedRate > 1.2f,
                            "Turn lagged, reversed or drifted after release");
                }
                require(std::abs(rate) < 1.7f, "Excess yaw during a steering transition");
                if (frame == 1 || frame == 10 || frame == 60) {
                    std::cout << " rate_" << frame << "=" << rate;
                }
            }
            std::cout << '\n';
        }
    }
}

void brakingTurn(const JoltRuntime& runtime)
{
    World source;
    ground(source);
    chassis(source, trackedId, tracked.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
    drive(simulation, trackedId, {}, 90);
    drive(simulation, trackedId, {1}, 75);
    drive(simulation, trackedId, {1, 1}, 30);
    float previous = heading(pose(simulation, trackedId));
    for (unsigned i = 0; i < 90; ++i) {
        drive(simulation, trackedId, {.steering = 1}, 1);
        const auto current = heading(pose(simulation, trackedId));
        const auto rate = wrapVehicleAngle(current - previous) / kinetik::core::simulationStepSeconds;
        require(rate > 0.6f && rate < 1.75f, "Lifting throttle interrupted steering into a pivot");
        previous = current;
    }
    require(std::abs(simulation.vehicleState(trackedId)->speed) < 0.1f, "Rolling turn did not settle into a pivot");
}

void turningLaunch(const JoltRuntime& runtime)
{
    for (const auto throttle : {0.55f, 1.0f, -1.0f}) {
        World source;
        ground(source);
        chassis(source, trackedId, tracked.kind);
        SimulationWorld simulation{runtime, source};
        require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
        drive(simulation, trackedId, {}, 90);
        drive(simulation, trackedId, {throttle, 1}, 60);
        const auto forward = -pose(simulation, trackedId).position[2];
        drive(simulation, trackedId, {throttle, 1}, 60);
        const auto current = pose(simulation, trackedId);
        const auto turn = heading(current);
        const auto speed = simulation.vehicleState(trackedId)->speed;
        std::cout << "turning_launch throttle=" << throttle << " yaw=" << turn << " speed=" << speed
                  << " z=" << current.position[2] << '\n';
        require(std::copysign(1.0f, throttle) * turn > 0.65f && throttle * speed > 1 &&
                throttle * forward > 0.5f && std::abs(current.position[0]) > 1.0f, "Turning launch pivoted instead of driving an arc");
    }
}

float movingTurn(const JoltRuntime& runtime, float throttle, float steering)
{
    World source;
    ground(source);
    chassis(source, trackedId, tracked.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
    drive(simulation, trackedId, {}, 90);
    drive(simulation, trackedId, {throttle}, 60);
    const auto start = pose(simulation, trackedId);
    const auto entrySpeed = simulation.vehicleState(trackedId).value().speed;
    auto priorYaw = heading(start);
    float turn = 0;
    float minimumSpeed = entrySpeed;
    for (unsigned tick = 0; tick < 60; ++tick) {
        drive(simulation, trackedId, {throttle, steering}, 1);
        const auto yaw = heading(pose(simulation, trackedId));
        turn += wrapVehicleAngle(yaw - priorYaw);
        priorYaw = yaw;
        minimumSpeed = std::min(minimumSpeed, simulation.vehicleState(trackedId).value().speed);
    }
    const auto finish = pose(simulation, trackedId);
    const auto forward = start.position[2] - finish.position[2];
    const auto lateral = finish.position[0] - start.position[0];
    std::cout << "moving_steer=" << steering << " turn=" << turn << " entry_speed=" << entrySpeed
              << " minimum_speed=" << minimumSpeed << " forward_m=" << forward
              << " lateral_m=" << lateral << '\n';
    const auto direction = std::copysign(1.0f, steering);
    require(minimumSpeed > 0.5f * entrySpeed && minimumSpeed > 1.0f && forward > 1.0f &&
            direction * turn > 0.05f && direction * lateral > 1.0f,
            "Moving tracks did not follow a forward arc in the requested direction");
    return turn;
}

float accelerate(const JoltRuntime& runtime, VehicleTuning tuning, SurfaceProfile surface)
{
    const auto id = tuning.kind == VehicleKind::tracked ? trackedId : wheeledId;
    World source;
    ground(source, surface);
    chassis(source, id, tuning.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(id, tuning), "Unsupported axle configuration");
    drive(simulation, id, {}, 90);
    const auto settled = simulation.vehicleState(id).value();
    require(settled.contacts == 2 * tuning.axles && settled.suspensionCompression > 0 &&
            settled.suspensionCompression < 1 && std::abs(settled.surfaceFriction - surfaceFriction(surface)) < 1e-5f,
            "Suspension or surface contact state differs from the configured chassis and ground");
    drive(simulation, id, {1}, 60);
    const auto speed = simulation.vehicleState(id).value().speed;
    std::cout << "tracked=" << (id == trackedId) << " axles=" << tuning.axles << " friction=" << settled.surfaceFriction
              << " compression=" << settled.suspensionCompression << " speed=" << speed << '\n';
    require(speed > 0 && speed <= tuning.maxSpeed + 0.001f && pose(simulation, id).position[2] < 0,
            "Driven wheels did not move forward within speed limits");
    return speed;
}

void trackedHandling(const JoltRuntime& runtime)
{
    bool responsive = true;
    for (const float direction : {1.0f, -1.0f}) {
        for (const auto input : {VehicleControl{}, VehicleControl{-direction}, VehicleControl{0, 1},
                                 VehicleControl{direction, 1}}) {
            World source;
            ground(source);
            chassis(source, trackedId, tracked.kind);
            SimulationWorld simulation{runtime, source};
            require(simulation.attachVehicle(trackedId, tracked), "Could not attach tracked chassis");
            drive(simulation, trackedId, {}, 90);
            drive(simulation, trackedId, {direction}, 60);
            const auto start = pose(simulation, trackedId);
            const auto entry = simulation.vehicleState(trackedId)->speed * direction;
            auto previous = heading(start);
            float travel = 0, turn = 0, wrongWay = 0, finalSpeed = 0;
            unsigned stopTick = 0;
            for (unsigned tick = 1; tick <= 90; ++tick) {
                drive(simulation, trackedId, input, 1);
                const auto current = pose(simulation, trackedId);
                const float delta = wrapVehicleAngle(heading(current) - previous);
                previous = heading(current);
                turn += delta;
                wrongWay += std::max(0.0f, -delta * (input.throttle == direction ? direction : 1.0f));
                travel = std::max(travel, direction * (start.position[2] - current.position[2]));
                finalSpeed = simulation.vehicleState(trackedId)->speed * direction;
                if (!stopTick && finalSpeed < 0.1f) {
                    stopTick = tick;
                }
            }
            std::cout << "handling entry=" << entry << " throttle=" << input.throttle << " steer=" << input.steering
                      << " stop_tick=" << stopTick << " travel=" << travel << " speed=" << finalSpeed
                      << " turn=" << turn << " wrong_way=" << wrongWay << '\n';
            responsive &= entry > 3 && wrongWay < 0.03f;
            if (input.throttle == direction) {
                responsive &= turn * direction > 0.5f && !stopTick;
            } else {
                responsive &= stopTick && stopTick <= 40 && travel < 3.0f;
                responsive &= input.throttle ? finalSpeed < -1 : std::abs(finalSpeed) < 0.1f;
                responsive &= input.steering ? turn > 1 : std::abs(turn) < 0.03f;
            }
        }
    }
    require(responsive, "Tracked stop, reversal or steering response outside limits");
}

struct TerrainRun {
    float launch;
    float cruise;
};

TerrainRun terrainRun(const JoltRuntime& runtime, unsigned axles, SurfaceProfile surface)
{
    World source;
    ground(source, surface);
    chassis(source, wheeledId, VehicleKind::wheeled);
    SimulationWorld simulation{runtime, source};
    auto tuning = wheeled;
    tuning.axles = axles;
    require(simulation.attachVehicle(wheeledId, tuning), "Could not attach wheel layout");
    drive(simulation, wheeledId, {}, 90);
    drive(simulation, wheeledId, {1}, 60);
    const auto launch = simulation.vehicleState(wheeledId)->speed;
    drive(simulation, wheeledId, {1}, 300);
    const auto cruise = simulation.vehicleState(wheeledId)->speed;
    std::cout << "terrain=" << surfaceFriction(surface) << " axles=" << axles << " launch=" << launch
              << " cruise=" << cruise << '\n';
    require(launch > 0 && cruise > launch && cruise <= tuning.maxSpeed + 0.001f, "Invalid drive speed");
    return {launch, cruise};
}

float mudStoppingDistance(const JoltRuntime& runtime, unsigned axles)
{
    World source;
    ground(source, SurfaceProfile::mud);
    chassis(source, wheeledId, VehicleKind::wheeled);
    SimulationWorld simulation{runtime, source};
    auto tuning = wheeled;
    tuning.axles = axles;
    require(simulation.attachVehicle(wheeledId, tuning), "Could not attach braking vehicle");
    drive(simulation, wheeledId, {}, 90);
    for (unsigned tick = 0; tick < 240 && simulation.vehicleState(wheeledId)->speed < 5; ++tick) {
        drive(simulation, wheeledId, {1}, 1);
    }
    const auto speed = simulation.vehicleState(wheeledId)->speed;
    require(speed >= 5 && speed < 5.15f, "Failed to reach braking speed");
    const auto start = pose(simulation, wheeledId).position[2];
    drive(simulation, wheeledId, {.brake = 1}, 180);
    const auto distance = start - pose(simulation, wheeledId).position[2];
    std::cout << "terrain_brake_axles=" << axles << " distance=" << distance << '\n';
    require(distance > 0 && std::abs(simulation.vehicleState(wheeledId)->speed) < 0.1f, "Failed to stop in mud");
    return distance;
}

float terrainTransition(const JoltRuntime& runtime, unsigned axles, float direction)
{
    World source;
    using enum SurfaceProfile;
    // Three 60 m sections. Start near the edge so even the heavy layout
    // reaches the road limit before its front wheels encounter rubble.
    box(source, floorId, {0, -0.5f, -25 * direction}, {10, 0.5f, 30}, {.friction = surfaceFriction(asphalt)});
    box(source, wallId, {0, -0.5f, -85 * direction}, {10, 0.5f, 30}, {.friction = surfaceFriction(rubble)});
    box(source, trackedId, {0, -0.5f, -145 * direction}, {10, 0.5f, 30}, {.friction = surfaceFriction(asphalt)});
    chassis(source, wheeledId, VehicleKind::wheeled);
    SimulationWorld simulation{runtime, source};
    auto tuning = wheeled;
    tuning.axles = axles;
    require(simulation.attachVehicle(wheeledId, tuning), "Failed to attach terrain vehicle");
    drive(simulation, wheeledId, {}, 90);
    float entry = 0, departure = 0, previous = 0;
    bool mixed = false;
    for (unsigned tick = 0; tick < 1200; ++tick) {
        drive(simulation, wheeledId, {direction}, 1);
        const auto state = simulation.vehicleState(wheeledId).value();
        const auto speed = direction * state.speed;
        const auto distance = -direction * pose(simulation, wheeledId).position[2];
        require(std::abs(speed - previous) < 0.5f, "Surface transition caused a speed discontinuity");
        previous = speed;
        if (distance < 53) entry = speed;
        if (distance < 113) departure = speed;
        mixed |= state.surfaceFriction > 0.71f && state.surfaceFriction < 0.99f;
        if (distance > 145) {
            std::cout << "terrain_transition=" << axles << " direction=" << direction << " entry=" << entry
                      << " exit=" << departure << " recovered=" << speed << '\n';
            require(mixed && state.contacts == 2 * axles && state.surfaceFriction == 1,
                    "Did not cross mixed contacts back onto asphalt");
            require(entry > 17.9f && departure > 0 && departure + 1 < entry && speed > departure + 1,
                    "Vehicle did not slow on rubble and recover on asphalt");
            return departure;
        }
    }
    throw std::runtime_error{"Vehicle failed to traverse the rubble strip"};
}

void terrainResponse(const JoltRuntime& runtime)
{
    using enum SurfaceProfile;
    for (auto surface : {asphalt, rubble, sand, mud, snow, ice}) {
        const auto road = terrainRun(runtime, 2, surface);
        const auto trail = terrainRun(runtime, 3, surface);
        const auto heavy = terrainRun(runtime, 4, surface);
        if (surface == asphalt) {
            require(road.launch > trail.launch + 0.15f && trail.launch > heavy.launch + 0.15f,
                    "Road launch order changed");
            require(road.cruise > 17.9f && trail.cruise > 17.9f && heavy.cruise > 17.9f,
                    "Road speed no longer reaches the configured limit");
        } else if (surface == ice) {
            require(std::abs(road.launch - trail.launch) < 0.15f && std::abs(road.launch - heavy.launch) < 0.15f,
                    "Off-road tread bypassed ice slip");
        } else {
            require(road.cruise + 1 < trail.cruise && trail.cruise + 1 < heavy.cruise,
                    "Loose terrain lost distinct wheel performance");
        }
    }
    const auto roadStop = mudStoppingDistance(runtime, 2);
    const auto trailStop = mudStoppingDistance(runtime, 3);
    const auto heavyStop = mudStoppingDistance(runtime, 4);
    require(roadStop > trailStop + 0.5f && trailStop > heavyStop + 0.3f, "Tyres lost mud braking differences");
}

void terrainTransitions(const JoltRuntime& runtime)
{
    for (const float direction : {1.0f, -1.0f}) {
        const auto road = terrainTransition(runtime, 2, direction);
        const auto trail = terrainTransition(runtime, 3, direction);
        const auto heavy = terrainTransition(runtime, 4, direction);
        require(road + 1 < trail && trail + 1 < heavy, "Rubble crossing reversed the drive order");
    }
}

void surfaces(const JoltRuntime& runtime)
{
    for (const auto& chassisTuning : {tracked, wheeled}) {
        const auto asphaltSpeed = accelerate(runtime, chassisTuning, SurfaceProfile::asphalt);
        const auto iceSpeed = accelerate(runtime, chassisTuning, SurfaceProfile::ice);
        require(asphaltSpeed > iceSpeed + 0.25f, "Ice and asphalt did not change forward traction");
        for (const auto surface : {SurfaceProfile::concrete, SurfaceProfile::sand, SurfaceProfile::mud,
                                   SurfaceProfile::snow, SurfaceProfile::rubble, SurfaceProfile::water}) {
            accelerate(runtime, chassisTuning, surface);
        }
    }
    for (unsigned count : {3u, 4u}) {
        auto tuning = wheeled;
        tuning.axles = count;
        accelerate(runtime, tuning, SurfaceProfile::concrete);
    }
}

void supportRemoval(const JoltRuntime& runtime)
{
    World source;
    ground(source);
    source.setDestructibleSegment(source.find(floorId).value(), DestructibleSegment{}).value();
    chassis(source, trackedId, tracked.kind);
    SimulationWorld simulation{runtime, source};
    require(simulation.attachVehicle(trackedId, tracked), "Failed to attach on a destructible surface");
    drive(simulation, trackedId, {}, 180);
    const auto resting = pose(simulation, trackedId);
    require(simulation.vehicleState(trackedId)->contacts == 8, "Missing support before destruction");
    drive(simulation, trackedId, {.turret = 1}, 60);
    const auto yaw = simulation.vehicleState(trackedId)->turretYaw;
    require(std::abs(yaw - std::numbers::pi_v<float> * 0.5f) < 1e-5f &&
            std::abs(heading(pose(simulation, trackedId)) - heading(resting)) < 0.01f,
            "Visual yaw changed chassis heading or stopped responding at rest");
    require(simulation.queueDamage(floorId, 100), "Damage to a supporting segment failed");
    drive(simulation, trackedId, {.steering = 1}, 30);
    require(std::abs(heading(pose(simulation, trackedId)) - heading(resting)) < 0.001f,
            "Turn assist applied yaw without a supporting surface");
    const auto airborne = simulation.vehicleState(trackedId).value();
    require(!airborne.contacts && airborne.surfaceFriction == 0 && airborne.turretYaw == yaw &&
            pose(simulation, trackedId).position[1] < resting.position[1] - 0.8f,
            "Vehicle remained supported after destruction or retained stale contact data");
}

void wheeledCoasting(const JoltRuntime& runtime)
{
    World source;
    ground(source);
    chassis(source, wheeledId, VehicleKind::wheeled);
    const auto coast = [&](float rollingResistance, float steering) {
        auto tuning = wheeled;
        tuning.grip = 0; // Isolate rolling resistance from tire forces and yaw assist.
        tuning.rollingResistance = rollingResistance;
        SimulationWorld simulation{runtime, source};
        require(simulation.attachVehicle(wheeledId, tuning), "Could not attach coasting vehicle");
        drive(simulation, wheeledId, {}, 90);
        require(simulation.applyImpulse(wheeledId, {0, 0, -5000}), "Could not start coasting");
        drive(simulation, wheeledId, {.steering = steering}, 30);
        const auto state = simulation.vehicleState(wheeledId).value();
        require(state.contacts == 4 && state.speed > 0 && state.steering == steering,
                "Coasting vehicle lost contact or ignored steering");
        return state.speed;
    };
    constexpr float rollingResistance = 0.4f;
    const auto freeSpeed = coast(0, 1);
    const auto straightSpeed = coast(rollingResistance, 0);
    const auto steeredSpeed = coast(rollingResistance, 1);
    require(freeSpeed - steeredSpeed > 1.0f && std::abs(steeredSpeed - straightSpeed) < 0.01f,
            "Steering disabled rolling resistance while coasting");
}

void rejectedCommands(const JoltRuntime& runtime)
{
    World source;
    ground(source);
    chassis(source, trackedId, tracked.kind);
    chassis(source, wheeledId, wheeled.kind, 6);
    SimulationWorld simulation{runtime, source};
    auto invalid = tracked;
    invalid.axles = 1;
    require(!simulation.attachVehicle({}, tracked) && !simulation.attachVehicle(floorId, tracked) &&
            !simulation.attachVehicle(trackedId, invalid) && !simulation.vehicleState(trackedId) &&
            !simulation.controlVehicle(trackedId, {}), "Attached invalid vehicle or controlled a plain body");
    invalid = tracked;
    invalid.centerOfMassY = -1;
    require(!simulation.attachVehicle(trackedId, invalid), "Accepted a centre of mass outside the chassis");
    require(simulation.attachVehicle(trackedId, tracked) && !simulation.attachVehicle(trackedId, wheeled),
            "Valid attachment failed after rejection or a duplicate was accepted");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    require(simulation.controlVehicle(trackedId, {.turret = -1}) &&
            simulation.controlVehicle(trackedId, {.turret = 1}) &&
            !simulation.controlVehicle(trackedId, {.turret = nan}) &&
            !simulation.controlVehicle(trackedId, {.brake = 2}), "Invalid input accepted");
    simulation.step();
    const auto yaw = simulation.vehicleState(trackedId)->turretYaw;
    require(yaw == advanceTurretYaw(0, 1, tracked), "Invalid command replaced the last valid control");
    simulation.step();
    require(simulation.vehicleState(trackedId)->turretYaw == yaw, "Consumed command repeated without new input");
    SimulationWorld constrained{runtime, source};
    require(constrained.constrainDistance(trackedId, wheeledId) && !constrained.attachVehicle(trackedId, tracked),
            "Attachment replaced an existing constraint");
}

void respawnVehicles(const JoltRuntime& runtime)
{
    constexpr Uuid blockerId{std::byte{5}};
    for (auto tuning : {tracked, wheeled}) {
        const auto id = tuning.kind == VehicleKind::tracked ? trackedId : wheeledId;
        tuning.turretSpeed = 1.25f;
        World source;
        ground(source);
        chassis(source, id, tuning.kind);
        const auto entity = source.find(id).value();
        auto authored = source.localTransform(entity).value().value();
        authored.rotation = {0, std::sin(0.1f), 0, std::cos(0.1f)};
        source.setLocalTransform(entity, authored).value();
        box(source, blockerId, {6, 0.88f, 0}, {0.3f, 0.25f, 0.3f}, {.motion = MotionType::kinematic});

        SimulationWorld simulation{runtime, source};
        const auto chassisEntity = simulation.world().find(id);
        require(!simulation.respawnVehicle(id) && !simulation.respawnVehicle({}),
                "Respawn accepted an unattached or absent vehicle");
        require(simulation.attachVehicle(id, tuning), "Could not attach respawn fixture");
        require(simulation.respawnVehicle(id), "Vehicle blocked its own spawn");
        drive(simulation, id, {.throttle = 1, .turret = 1}, 180);
        require(std::abs(pose(simulation, id).position[2]) > chassisExtents[2] + 1,
                "Vehicle did not leave the spawn");

        constexpr unsigned moveTicks = 60;
        constexpr float blockerSpeed = 6.0f / (moveTicks * kinetik::core::simulationStepSeconds);
        const auto moveBlocker = [&](float speed) {
            require(simulation.setKinematicVelocity(blockerId, {speed, 0, 0}), "Could not move the spawn blocker");
            drive(simulation, id, {.throttle = 1, .steering = 0.25f, .turret = 1}, moveTicks);
            require(simulation.setKinematicVelocity(blockerId, {}), "Could not stop the spawn blocker");
        };
        moveBlocker(-blockerSpeed);
        const auto body = std::ranges::find(simulation.bodies(), id, &BodyState::id);
        require(body != simulation.bodies().end(), "Vehicle body missing before respawn");
        const auto velocity = body->velocityMps;
        const auto oldPose = pose(simulation, id);
        const auto oldDrive = simulation.vehicleState(id).value();
        require(oldDrive.turretYaw != 0 && oldDrive.contacts > 0 && std::abs(oldDrive.speed) > 1,
                "Respawn fixture did not exercise the drive controller");
        require(simulation.controlVehicle(id, {.turret = -1}), "Could not queue input before blocked respawn");
        require(!simulation.respawnVehicle(id) && pose(simulation, id) == oldPose &&
                    simulation.vehicleState(id) == oldDrive && body->velocityMps == velocity,
                "Blocked respawn changed the pose, velocity or controller");
        simulation.step();
        require(simulation.vehicleState(id)->turretYaw == advanceTurretYaw(oldDrive.turretYaw, -1, tuning),
                "Blocked respawn consumed the pending input");

        moveBlocker(blockerSpeed);
        require(simulation.controlVehicle(id, {.throttle = 1, .steering = 1, .turret = 1}),
                "Could not queue input before successful respawn");
        require(simulation.respawnVehicle(id), "Cleared spawn did not allow retry");
        const auto spawn = pose(simulation, id);
        require(spawn.scale == authored.scale && std::abs(spawn.position[1] - authored.position[1]) < 1e-6f &&
                    spawn.position[0] == authored.position[0] && spawn.position[2] == authored.position[2] &&
                    std::ranges::equal(spawn.rotation, authored.rotation, [](float a, float b) {
                        return std::abs(a - b) < 1e-6f;
                    }),
                "Respawn did not restore the authored transform");
        require(simulation.vehicleState(id) == VehicleState{} && body->velocityMps == Position{} && body->active &&
                    simulation.bodies().size() == 3 && simulation.world().find(id) == chassisEntity,
                "Respawn did not clear state or replaced the chassis");
        simulation.step();
        const auto neutral = simulation.vehicleState(id).value();
        require(neutral.turretYaw == 0 && neutral.steering == 0 && std::abs(neutral.speed) < 0.01f,
                "Respawn retained the previous input or motion");
        drive(simulation, id, {.turret = 1}, 1);
        require(simulation.vehicleState(id)->turretYaw == advanceTurretYaw(0, 1, tuning),
                "Respawn lost custom vehicle tuning");
    }

    World source;
    ground(source);
    // Exactly touching the floor is not an occupied spawn.
    box(source, trackedId, {0, chassisExtents[1], 0}, chassisExtents,
        {.motion = MotionType::dynamic, .massKg = 2400});
    SimulationWorld touching{runtime, source};
    require(touching.attachVehicle(trackedId, tracked) && touching.respawnVehicle(trackedId),
            "Touching the floor blocked vehicle respawn");
}

void steeringChecks(const JoltRuntime& runtime)
{
    steeringResponse(runtime);
    brakingTurn(runtime);
    trackedHandling(runtime);
    steeringAndBraking(runtime, 2);
    steeringAndBraking(runtime, 3);
    steeringAndBraking(runtime, 4);
    turningLaunch(runtime);
    for (const float steering : {-1.0f, -0.5f, -0.25f, 0.25f, 0.5f, 1.0f}) {
        pivot(runtime, steering);
    }
    const auto mild = movingTurn(runtime, 0.6f, 0.25f);
    const auto medium = movingTurn(runtime, 0.6f, 0.5f);
    const auto right = movingTurn(runtime, 1.0f, 1.0f);
    const auto left = movingTurn(runtime, 1.0f, -1.0f);
    require(std::abs(right + left) < 0.1f, "Full keyboard turns are asymmetric");
    require(medium > mild + 0.05f, "Increasing tracked steering did not increase the moving turn rate");
}

void worldChecks(const JoltRuntime& runtime)
{
    rejectedCommands(runtime);
    respawnVehicles(runtime);
    trackedLaunches(runtime);
    sharedPassage(runtime);
    stationaryWheels(runtime);
    fullThrottleImpact(runtime);
    surfaces(runtime);
    supportRemoval(runtime);
    wheeledCoasting(runtime);
}

} // namespace

int main(int argc, char** argv) try
{
    const JoltRuntime runtime;
    struct Scenario {
        std::string_view name;
        void (*run)(const JoltRuntime&);
    };
    constexpr Scenario scenarios[] = {
        {"world", worldChecks}, {"steering", steeringChecks},
        {"terrain", terrainResponse}, {"transitions", terrainTransitions}};
    bool ran = false;
    for (const auto& scenario : scenarios) {
        if (argc == 1 || (argc == 2 && scenario.name == argv[1])) {
            scenario.run(runtime);
            ran = true;
        }
    }
    require(ran, "Unknown vehicle world scenario");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
