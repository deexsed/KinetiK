#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kinetik::sandbox {

struct TrackPoint {
    double y, z, pitch;
};

// Distance in [0, 2*(base+pi*radius)), starting under the leading wheel.
// The contact run moves towards +Z when the chassis drives towards -Z.
[[nodiscard]] inline TrackPoint trackPoint(double base, double radius, double distance) noexcept
{
    const double half = base + std::numbers::pi * radius;
    const bool top = distance >= half;
    const double run = top ? distance - half : distance;
    const double sign = top ? -1 : 1;
    const double bend = std::max(0.0, run - base) / radius;
    return {-sign * radius * std::cos(bend),
            sign * (std::min(run, base) - base / 2 + radius * std::sin(bend)),
            -bend - (top ? std::numbers::pi : 0)};
}

} // namespace kinetik::sandbox
