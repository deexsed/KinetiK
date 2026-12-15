#pragma once

#include "team_colors.hpp"

#include <kinetik/core/time.hpp>
#include <kinetik/game/lineup.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/quality.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace kinetik::sandbox {

// Team identification and the disabled state always take precedence over paint.
inline TeamColor hullPaint(const network::Actor& actor, const game::Skin* skin)
{
    auto color = vehiclePaint(actor.participant);
    if (skin && actor.participant && actor.participant->health) {
        for (std::size_t i = 0; i < 3; ++i) color[i] = std::lerp(color[i], skin->paint[i], 0.35f);
    }
    return color;
}

// Per vehicle, one pair of particles per emission. World-space points survive
// turns but never a change of life. No trail data enters physics or replication.
class MovementTrail {
    using Time = core::MonotonicClock::time_point;
    using Vec = std::array<float, 3>;
    using Vertex = rendering::DebugVertex;
    struct Pair {
        Time birth;
        std::array<Vec, 2> points;
    };
    static constexpr auto cadence = std::chrono::milliseconds{70};
    static constexpr auto lifetime = 6 * cadence;
    std::array<Pair, 6> samples_{};
    std::size_t count_{};
    std::size_t cursor_{};
    std::uint16_t life_{};
    game::Trail trail_{};

public:
    void bind(const network::Actor& actor, const game::Skin* skin)
    {
        const bool live = actor.participant && actor.participant->health;
        const auto trail = live && skin ? skin->trail : game::Trail::none;
        if (trail != trail_ || (live && actor.participant->life != life_)) {
            count_ = cursor_ = 0;
            trail_ = trail;
            if (live) life_ = actor.participant->life;
        }
    }

    void append(std::vector<Vertex>& out, const network::Actor& actor, Time now, std::size_t budget,
                const std::array<float, 16>& view)
    {
        if (trail_ == game::Trail::none) return;
        const auto last = (cursor_ + samples_.size() - 1) % samples_.size();
        if ((!count_ || now - samples_[last].birth >= cadence) &&
            std::hypot(actor.velocity[0], actor.velocity[2]) > 0.8f) {
            const auto tuning = physics::vehicleTuning(actor.vehicle->kind);
            const auto wheelY = tuning.suspensionMountY - std::lerp(tuning.suspensionMaxLength,
                tuning.suspensionMinLength, actor.vehicle->suspensionCompression);
            const auto back = rendering::rotateOffset(actor.rotation, Vec{0, 0, 1});
            const bool reversing = back[0] * actor.velocity[0] + back[2] * actor.velocity[2] > 0;
            auto& pair = samples_[cursor_];
            pair.birth = now;
            for (std::size_t i = 0; i < pair.points.size(); ++i) {
                const Vec local{i ? tuning.trackHalfWidth : -tuning.trackHalfWidth, wheelY - 0.5f * tuning.wheelRadius,
                                (reversing ? -1.f : 1.f) * (0.5f * tuning.wheelbase + tuning.wheelRadius)};
                const auto offset = rendering::rotateOffset(actor.rotation, local);
                for (std::size_t j = 0; j < 3; ++j) pair.points[i][j] = actor.position[j] + static_cast<float>(offset[j]);
            }
            cursor_ = (cursor_ + 1) % samples_.size();
            count_ = std::min(count_ + 1, samples_.size());
        }
        if (!count_) return;
        const auto axis = [&](std::size_t row) {
            const float length = std::hypot(view[row], view[row + 4], view[row + 8]);
            if (!std::isfinite(length) || length <= 0) throw std::invalid_argument{"Invalid trail camera axis"};
            return Vec{view[row] / length, view[row + 4] / length, view[row + 8] / length};
        };
        const auto right = axis(0);
        const auto up = axis(1);
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& pair = samples_[(cursor_ + samples_.size() - count_ + i) % samples_.size()];
            if (now - pair.birth >= lifetime) continue;
            const float age = std::chrono::duration<float>(now - pair.birth) / lifetime;
            const bool sparks = trail_ == game::Trail::spark;
            const float width = sparks ? 0.036f : 0.18f + 0.26f * age;
            const float elevation = sparks ? 0.9f * age * (1.f - age) : 0.28f * age;
            const TeamColor color = sparks ? TeamColor{2.f, 0.7f, 0.04f, 1.f - age}
                                           : TeamColor{0.48f, 0.33f, 0.21f, 0.26f * (1.f - age)};
            if (out.size() + (sparks ? 24u : 48u) > budget) return;
            for (std::size_t side = 0; side < pair.points.size(); ++side) {
                const auto& point = pair.points[side];
                const auto [x, y, z] = point;
                const auto& other = pair.points[1 - side];
                const float drift = sparks ? 0.f : age * 0.12f;
                const Vertex center{{x + (x - other[0]) * drift, y + elevation, z + (z - other[2]) * drift}, color};
                auto rim = color;
                rim[3] = 0;
                const auto offset = [&](const Vec& direction, float scale) {
                    Vertex vertex{center.position, rim};
                    for (std::size_t j = 0; j < 3; ++j) vertex.position[j] += direction[j] * scale;
                    return vertex;
                };
                const std::array edge{offset(right, -width), offset(up, sparks ? 0.18f : width),
                                      offset(right, width), offset(up, -width)};
                for (std::size_t j = 0; j < edge.size(); ++j) {
                    const auto& a = edge[j];
                    const auto& b = edge[(j + 1) % edge.size()];
                    if (sparks) {
                        out.insert(out.end(), {center, a, b});
                    } else {
                        // Round the dust plume so it stays soft even when frames are far apart.
                        Vertex corner{center.position, rim};
                        for (std::size_t k = 0; k < 3; ++k) {
                            corner.position[k] += ((a.position[k] - center.position[k]) +
                                                   (b.position[k] - center.position[k])) / std::numbers::sqrt2_v<float>;
                        }
                        out.insert(out.end(), {center, a, corner, center, corner, b});
                    }
                }
            }
        }
    }
};

} // namespace kinetik::sandbox
