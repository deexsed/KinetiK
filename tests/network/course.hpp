#pragma once

#include "wire.hpp"
#include "vehicle_rig.hpp"

#include <kinetik/core/time.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace kinetik::network_test {

using Clock = core::MonotonicClock;
using namespace std::chrono_literals;
using test::VehicleRig;

constexpr auto tickInterval = std::chrono::duration_cast<Clock::duration>(core::simulationStep);
constexpr auto timeout = 45s;
constexpr auto barrierAckLimit = 500ms;
constexpr auto spawn = test::Vector3{0.0F, VehicleRig::spawnHeight, 0.0F};
constexpr float barrierNearEdgeZ = -4.0F;
constexpr float courseExitZ = -7.0F;

inline std::size_t findBarrier(const serialization::CollisionAsset& asset)
{
    const auto id = serialization::parseUuid("c9fdaa9d-afa1-424c-82eb-3ffb8724f2cb");
    const auto box = std::ranges::find(asset.boxes, id, &serialization::StaticBox::id);
    if (box == asset.boxes.end() || std::abs(box->center[2] + box->halfExtents[2] - barrierNearEdgeZ) > 0.001F) {
        throw std::runtime_error("course is missing the expected barrier geometry");
    }
    return static_cast<std::size_t>(box - asset.boxes.begin());
}

inline ChassisPacket chassisPacket(const test::ChassisState& state)
{
    return {state.position, state.rotation, state.linearVelocity, state.angularVelocity};
}

inline test::ChassisState chassisState(const ChassisPacket& state)
{
    return {state.position, state.rotation, state.linearVelocity, state.angularVelocity};
}

inline bool penetratedBarrier(const ChassisPacket& state)
{
    // Centre alone provides a robust invariant regardless of suspension pitch.
    return state.position[2] <= barrierNearEdgeZ;
}

inline bool reachedExit(const ChassisPacket& state)
{
    return state.position[2] <= courseExitZ;
}

inline void settle(VehicleRig& rig)
{
    for (int tick = 0; tick < 90; ++tick) {
        rig.step({});
    }
}

} // namespace kinetik::network_test
