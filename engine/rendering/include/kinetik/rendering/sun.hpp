#pragma once

#include <kinetik/world/lighting.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace kinetik::rendering {

struct SunProjection {
    std::array<float, 3> direction;
    std::array<float, 16> clipFromWorld;
};

// Light-space right, down and forward in world coordinates.
[[nodiscard]] inline auto sunAxes(world::Lighting light)
{
    if (!world::validLighting(light)) throw std::invalid_argument{"Invalid sunlight"};
    constexpr double radians = std::numbers::pi / 180;
    const double azimuth = light.azimuthDegrees * radians;
    const double elevation = light.elevationDegrees * radians;
    const double sa = std::sin(azimuth), ca = std::cos(azimuth);
    const double se = std::sin(elevation), ce = std::cos(elevation);
    return std::array{
        std::array{ca, 0.0, -sa},
        std::array{sa * se, -ce, ca * se},
        std::array{-sa * ce, -se, -ca * ce}};
}

// Orthographic light volume centred on the orbit pivot in metres. Snap its
// lateral axes to shadow texels so small camera movements do not shimmer.
[[nodiscard]] inline SunProjection sunProjection(world::Lighting light, std::array<double, 3> pivot,
                                                 double radius, std::uint32_t resolution)
{
    if (!std::isfinite(radius) || radius < 1 || !resolution) {
        throw std::invalid_argument{"Invalid shadow volume"};
    }
    const auto axes = sunAxes(light);
    SunProjection sun{};
    for (int row = 0; row < 3; ++row) {
        sun.direction[row] = static_cast<float>(-axes[2][row]);
        // Allow elevated casters outside the lateral radius to cast into view.
        const double scale = row == 2 ? 0.25 / radius : 1.0 / radius;
        double centre = 0;
        for (int column = 0; column < 3; ++column) {
            sun.clipFromWorld[4 * column + row] = static_cast<float>(scale * axes[row][column]);
            centre += axes[row][column] * pivot[column];
        }
        const double halfSize = 0.5 * resolution;
        const double offset = row == 2 ? 0.5 - centre * scale : -std::round(centre * scale * halfSize) / halfSize;
        if (!std::isfinite(offset) || std::abs(offset) > std::numeric_limits<float>::max()) {
            throw std::invalid_argument{"Shadow pivot outside the supported range"};
        }
        sun.clipFromWorld[12 + row] = static_cast<float>(offset);
    }
    sun.clipFromWorld[15] = 1;
    return sun;
}

} // namespace kinetik::rendering
