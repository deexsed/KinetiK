#pragma once

#include "vehicle_parts.hpp"

#include <kinetik/core/time.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <optional>

namespace kinetik::sandbox {

enum class HullSurface { clean, dusty, wet };

// Local presentation only. Coordinates below are the Y-up glTF sockets in metres.
class BasaltVisual {
    using Time = core::MonotonicClock::time_point;
    using Vec = std::array<float, 3>;
    using Color = std::array<float, 4>;
    using Vertex = rendering::DebugVertex;
    struct Puff {
        Vec point;
        Time born;
        float intensity;
        bool smoke;
    };

    Time last_{}, started_{}, emitted_{};
    std::optional<std::uint16_t> life_;
    float speed_{}, rotation_{}, angularSpeed_{}, load_{}, power_{}, signal_{}, damage_{}, shake_{};
    unsigned level_{};
    std::array<Puff, 24> puffs_{};
    std::size_t cursor_{};
    Vec origin_{};
    std::array<float, 4> orientation_{};
    float scale_{}, coating_{}, heat_{};

    Vec point(float x, float y, float z) const
    {
        auto p = origin_;
        const auto offset = rendering::rotateOffset(orientation_, Vec{x, y, z});
        for (unsigned i = 0; i < 3; ++i) p[i] += scale_ * static_cast<float>(offset[i]);
        return p;
    }

    static float seconds(Time a, Time b) { return std::chrono::duration<float>(a - b).count(); }

public:
    unsigned level() const { return level_; }
    float angle() const { return rotation_; }
    float lift() const { return shake_; }
    std::array<float, 5> surface() const { return {power_, signal_, damage_, coating_, heat_}; }

    void update(const network::Actor& actor, Time now, float fit, float pixels, float fullDetail,
                HullSurface finish, const Vec& origin)
    {
        const auto life = actor.participant ? actor.participant->life : std::uint16_t{};
        const float speed = std::hypot(actor.velocity[0], actor.velocity[2]);
        if (!life_ || *life_ != life) {
            *this = {};
            life_ = life;
            started_ = last_ = now;
            speed_ = speed;
        }
        // A little hysteresis keeps the fans from popping on and off at a threshold.
        const std::array limits{fullDetail * 1.6f, fullDetail * .8f, fullDetail * .36f};
        while (level_ < limits.size() && pixels < limits[level_] * .95f) ++level_;
        while (level_ && pixels > limits[level_ - 1] * 1.05f) --level_;

        const float dt = std::clamp(seconds(now, last_), 0.f, .1f);
        last_ = now;
        const float age = seconds(now, started_);
        const float acceleration = dt > 0 ? (speed - speed_) / dt : 0;
        speed_ = speed;
        const bool live = !actor.participant || actor.participant->health;
        damage_ = actor.participant ? 1 - actor.participant->health * .01f : 0;
        const float target = live ? std::clamp(speed / 12 + .024f * acceleration, 0.f, 1.f) : 0.f;
        load_ = std::lerp(load_, target, 1 - std::exp(-dt * 4));
        const float targetRadiansPerSecond = live ? (4.2f + 10.f * load_) * std::min(1.f, age * 2) : 0;
        angularSpeed_ = std::lerp(angularSpeed_, targetRadiansPerSecond, 1 - std::exp(-dt * (live ? 4.f : 1.8f)));
        // Cap apparent blade travel to less than half a blade pitch at low frame rates.
        rotation_ = std::fmod(rotation_ + std::min(.26f, dt * angularSpeed_), 2 * std::numbers::pi_v<float>);
        const auto back = rendering::rotateOffset(actor.rotation, Vec{0, 0, 1});
        const bool reverse = actor.velocity[0]*back[0] + actor.velocity[2]*back[2] > .45;
        signal_ = reverse ? -1.f : std::max(acceleration < -1.4f ? 1.f : 0.f, signal_ - dt * 3);
        power_ = live ? std::clamp(age * 5, 0.f, 1.f) + std::clamp((load_ - .25f) * 2, 0.f, 1.f) : 0;
        shake_ = live ? .0015f * std::sin(age * 48) * (1 - load_) * std::min(1.f, age * 3) : 0;
        orientation_ = actor.rotation;
        origin_ = origin;
        scale_ = fit;
        coating_ = finish == HullSurface::dusty ? -1.f : finish == HullSurface::wet ? 1.f : 0.f;
        heat_ = live && !level_ && load_ > .45f ? .005f + .995f * std::fmod(age * 1.85f, 1.f) : 0.f;
        if (damage_ < .45f) {
            for (auto& p : puffs_) if (p.smoke) p.intensity = 0;
        }
        if (level_ >= 2 || seconds(now, emitted_) < .085f) return;
        emitted_ = now;
        const auto emit = [&](Vec p, float strength, bool smoke) {
            puffs_[cursor_++ % puffs_.size()] = {p, now, strength, smoke};
        };
        if (live) {
            const float strength = .11f + .23f * load_ + .19f * std::max(0.f, 1 - age * 2);
            for (float side : {-1.f, 1.f}) emit(point(side*.4416f, .228f, 1.67f), strength, false);
        }
        if (damage_ >= .45f) emit(point(0, .87f, 1.08f), damage_ * .58f, true);
    }

    void append(std::vector<Vertex>& out, std::size_t budget, const std::array<float, 16>& view) const
    {
        if (level_ >= 2) return;
        const auto axis = [&](unsigned i) {
            const auto length = std::hypot(view[i], view[i+4], view[i+8]);
            if (!(length > 0)) throw std::invalid_argument{"Invalid vehicle camera"};
            return Vec{view[i]/length, view[i+4]/length, view[i+8]/length};
        };
        const auto right = axis(0), up = axis(1);
        const auto spot = [&](Vec p, Color color, Vec u, Vec v, float width, float height) {
            if (out.size() + 24 > budget) return;
            const Vertex center{p, color};
            color[3] = 0;
            const auto rim = [&](unsigned i) {
                const float a = i * std::numbers::pi_v<float> / 4;
                auto q = p;
                for (unsigned k = 0; k < 3; ++k) q[k] += width * std::cos(a) * u[k] + height * std::sin(a) * v[k];
                return Vertex{q, color};
            };
            auto prev = rim(0);
            for (unsigned i = 1; i <= 8; ++i) {
                auto next = rim(i);
                out.insert(out.end(), {center, prev, next});
                prev = next;
            }
        };
        for (const auto& p : puffs_) {
            const float t = seconds(last_, p.born);
            if (!p.intensity || t >= .65f || t < 0) continue;
            auto pos = p.point;
            pos[1] += t * (p.smoke ? 1.7f : .56f);
            pos[0] += t * .16f * std::sin(seconds(p.born, started_) * 18);
            const float radius = .055f + t * (p.smoke ? .62f : .39f);
            const float c = p.smoke ? .035f : .34f;
            spot(pos, {c,c,c, p.intensity * (1 - t / .65f)}, right, up, radius, radius);
        }
        if (level_) return;
        const float age = seconds(last_, started_);
        if (coating_ && speed_ > 1 && damage_ < 1) {
            const bool wet = coating_ > 0;
            for (float side : {-1.f, 1.f}) {
                for (int i = 0; i < 3; ++i) {
                    const float t = std::fmod(age * 2.4f + i / 3.f, 1.f);
                    const float amount = (1 - t) * load_ * .17f;
                    const auto p = point(side * (1 + t*.24f), -.25f + t * .32f, 1.52f + t * .8f);
                    const Color color = wet ? Color{.53f, .65f, .76f, amount} : Color{.47f, .32f, .18f, amount};
                    spot(p, color, right, up, .13f + t*.31f, .12f + t*.28f);
                }
            }
        }
        if (damage_ >= .99f) {
            const float flicker = std::sin(age * 21) * .07f;
            spot(point(0, 1, 1.08f), {2.f,.32f,.025f,.78f}, right, up, .29f, .51f + flicker);
            spot(point(0, .94f, 1.08f), {2.f,1.f,.17f,.9f}, right, up, .16f, .29f - flicker);
        }
        for (float side : {-1.f, 1.f}) {
            if (damage_ > .7f) {
                const float t = std::fmod(age * 2.3f + .12f * side + 1, 1.f);
                spot(point(side * (.39f + t*.28f), .87f + 1.5f*t*(1-t), 1.24f+t*.48f),
                     {2.f,.55f,.03f,1-t}, right, up, .024f, .052f);
            }
        }
    }
};

} // namespace kinetik::sandbox
