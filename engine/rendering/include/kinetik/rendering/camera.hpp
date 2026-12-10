#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace kinetik::rendering {

// Column-major projection for column vectors in a right-handed view with -Z forward.
// Aspect ratio is width / height. Distances are positive metres, and the vertical field of view is in radians.
// Depth maps from near=0 to far=1, and Y is flipped for a Vulkan viewport with positive height.
// Throws std::invalid_argument when parameters cannot represent a finite, non-degenerate float projection.
[[nodiscard]] inline std::array<float, 16> perspectiveProjection(float verticalFovRadians, float aspectRatio,
                                                                float nearMetres, float farMetres)
{
    if (!std::isfinite(verticalFovRadians) || verticalFovRadians <= 0.0f ||
        verticalFovRadians >= std::numbers::pi_v<double> || !std::isfinite(aspectRatio) || aspectRatio <= 0.0f ||
        !std::isfinite(nearMetres) || !std::isfinite(farMetres) || nearMetres <= 0.0f || farMetres <= nearMetres) {
        throw std::invalid_argument{"Invalid perspective projection parameters"};
    }

    const auto coefficient = [](double value) {
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
            throw std::invalid_argument{"Perspective projection coefficient is out of float range"};
        }
        const auto result = static_cast<float>(value);
        if (result == 0.0f) {
            throw std::invalid_argument{"Perspective projection coefficient rounded to zero"};
        }
        return result;
    };

    const double focalY = 1.0 / std::tan(static_cast<double>(verticalFovRadians) / 2.0);
    const double depthScale = -static_cast<double>(farMetres) / (static_cast<double>(farMetres) - nearMetres);
    const auto depth = coefficient(depthScale);
    if (depth == -1.0f) {
        throw std::invalid_argument{"Perspective projection far plane rounded to infinity"};
    }

    return {coefficient(focalY / aspectRatio), 0.0f, 0.0f, 0.0f,
            0.0f, coefficient(-focalY), 0.0f, 0.0f,
            0.0f, 0.0f, depth, -1.0f,
            0.0f, 0.0f, coefficient(depthScale * nearMetres), 0.0f};
}

} // namespace kinetik::rendering
