#pragma once

#include <kinetik/world/world.hpp>

#include <array>

namespace kinetik::rendering {

// Shared linear RGBA palette for physics overlays in Studio and Sandbox.
[[nodiscard]] constexpr std::array<float, 4> colliderColor(world::MotionType motion) noexcept
{
    using enum world::MotionType;
    if (motion == dynamic) {
        return {1.0f, 0.54f, 0.08f, 1.0f};
    }
    if (motion == kinematic) {
        return {0.18f, 0.56f, 1.0f, 1.0f};
    }
    return {0.08f, 1.0f, 0.52f, 1.0f};
}

} // namespace kinetik::rendering
