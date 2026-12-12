#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/segment_state.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace kinetik::serialization {

struct MapPackage;

// Full state after a completed tick, including intact and destroyed segments.
// Revision is the shared KMAP content digest, not the collision-only digest.
struct DestructionState {
    core::Uuid map;
    Revision revision;
    core::SimulationTicks tick;
    std::vector<world::SegmentState> segments;

    bool operator==(const DestructionState&) const = default;
};

inline constexpr std::size_t minDestructionStateBytes = 100;
inline constexpr std::size_t maxDestructionStateBytes = minDestructionStateBytes + 20 * maxCollisionBoxes;

// Synchronous, borrowing inputs only for the call. Invalid data throws std::runtime_error.
// Segment UUIDs must be strictly increasing. Before applying a decoded snapshot the
// simulation must also check the expected map, revision, segment set and authored limits.
[[nodiscard]] std::vector<std::byte> encodeDestructionState(const DestructionState& state);
[[nodiscard]] DestructionState decodeDestructionState(std::span<const std::byte> bytes);
// Also require the identity and content revision of the loaded package.
[[nodiscard]] DestructionState decodeDestructionState(std::span<const std::byte> bytes, const MapPackage& map);

} // namespace kinetik::serialization
