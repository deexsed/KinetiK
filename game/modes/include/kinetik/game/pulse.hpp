#pragma once

#include <kinetik/core/time.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace kinetik::game {

// Arcade pulse for the first TDM loadout. All values are server-owned.
struct Pulse {
    static constexpr std::uint8_t damage = 50;
    static constexpr core::SimulationTicks interval{15};
    static constexpr float range = 24.0f; // World metres.

    // The simulation supplies a column-major rigid pose with positive scale.
    // Strip visual scale before applying local yaw in radians about -Y.
    [[nodiscard]] static std::array<float, 3> displacement(const std::array<double, 16>& pose, float yaw,
                                                         float reach = range)
    {
        const auto right = std::hypot(pose[0], pose[1], pose[2]);
        const auto back = std::hypot(pose[8], pose[9], pose[10]);
        if (!(right > 0 && back > 0) || !std::isfinite(right) || !std::isfinite(back) || !std::isfinite(yaw)) {
            throw std::invalid_argument{"Invalid pulse pose"};
        }
        if (!(reach > 0.f) || !std::isfinite(reach)) throw std::invalid_argument{"Invalid pulse reach"};
        const auto x = reach * std::sin(yaw) / right;
        const auto z = -reach * std::cos(yaw) / back;
        std::array<float, 3> travel{};
        for (std::size_t i = 0; i < travel.size(); ++i) {
            travel[i] = static_cast<float>(x * pose[i] + z * pose[8 + i]);
        }
        return travel;
    }
};

} // namespace kinetik::game
