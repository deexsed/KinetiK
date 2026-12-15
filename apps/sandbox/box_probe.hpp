#pragma once

#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace kinetik::sandbox {

// First fraction along a finite world-space displacement through a KCOL box.
[[nodiscard]] inline std::optional<double> boxEntry(const serialization::StaticBox& box,
    const std::array<float, 3>& pivot, const std::array<double, 3>& ray, double padding = 0) noexcept
{
    const auto& [x, y, z, w] = box.rotation;
    const std::array inverse{-x, -y, -z, w};
    const std::array offset{pivot[0] - box.center[0], pivot[1] - box.center[1], pivot[2] - box.center[2]};
    const auto origin = rendering::rotateOffset(inverse, offset);
    const auto direction = rendering::rotateOffset(inverse, ray);
    double enter = 0, exit = 1;
    for (std::size_t axis = 0; axis < 3 && enter <= exit; ++axis) {
        const double half = box.halfExtents[axis] + padding;
        if (std::abs(direction[axis]) < 1e-9) {
            if (std::abs(origin[axis]) > half) {
                exit = -1;
            }
            continue;
        }
        const double a = (-half - origin[axis]) / direction[axis];
        const double b = (half - origin[axis]) / direction[axis];
        enter = std::max(enter, std::min(a, b));
        exit = std::min(exit, std::max(a, b));
    }
    if (enter > exit) return std::nullopt;
    return enter;
}

} // namespace kinetik::sandbox
