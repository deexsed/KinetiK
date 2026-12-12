#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/core/time.hpp>

#include <cstdint>

namespace kinetik::world {

// Stable fragment UUID and remaining health. Zero denotes a destroyed segment.
struct SegmentState {
    core::Uuid id;
    std::uint32_t health;

    bool operator==(const SegmentState&) const = default;

    [[nodiscard]] bool matches(const core::Uuid& expected, std::uint32_t initial, core::SimulationTicks tick) const noexcept
    {
        return id == expected && health <= initial && (tick.count() != 0 || health == initial);
    }
};

} // namespace kinetik::world
