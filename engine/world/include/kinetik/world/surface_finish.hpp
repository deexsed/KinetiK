#pragma once

#include <array>
#include <cstddef>

namespace kinetik::world {

// Visual presets for all primitives of a mesh instance, independent of physics.
enum class SurfaceFinish { chalk, clay, graphite };

inline constexpr std::array surfaceFinishes{SurfaceFinish::chalk, SurfaceFinish::clay, SurfaceFinish::graphite};

[[nodiscard]] constexpr bool validSurfaceFinish(SurfaceFinish value) noexcept
{
    return static_cast<std::size_t>(value) < surfaceFinishes.size();
}

} // namespace kinetik::world
