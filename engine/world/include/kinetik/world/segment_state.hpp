#pragma once

#include <kinetik/core/uuid.hpp>

#include <cstdint>

namespace kinetik::world {

// Stable fragment UUID and remaining health. Zero denotes a destroyed segment.
struct SegmentState {
    core::Uuid id;
    std::uint32_t health;

    bool operator==(const SegmentState&) const = default;
};

} // namespace kinetik::world
