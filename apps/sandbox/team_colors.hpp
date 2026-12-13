#pragma once

#include <kinetik/network/protocol.hpp>

#include <array>
#include <optional>

namespace kinetik::sandbox {

// Linear RGB shared by vehicle paint and the corresponding scoreboard panels.
using TeamColor = std::array<float, 4>;
inline constexpr std::array teamColors{TeamColor{0.04f, 0.77f, 1, 1}, TeamColor{1, 0.39f, 0.075f, 1}};
inline constexpr TeamColor disabledPaint{0.055f, 0.064f, 0.078f, 1};

[[nodiscard]] inline TeamColor vehiclePaint(const std::optional<network::Participant>& participant)
{
    if (!participant) return {};
    if (!participant->health) return disabledPaint;
    auto paint = teamColors.at(participant->team);
    paint[3] = 0.92f;
    return paint;
}

} // namespace kinetik::sandbox
