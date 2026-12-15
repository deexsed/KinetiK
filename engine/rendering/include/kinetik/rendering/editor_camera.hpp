#pragma once

#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/scene_bounds.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace kinetik::rendering {

// Orbit camera for a Y-up, right-handed editor viewport. State uses metres and
// radians. Mutations return false for invalid input or an unchanged camera.
class EditorCamera final {
public:
    [[nodiscard]] bool operator==(const EditorCamera&) const = default;

    [[nodiscard]] std::array<double, 3> pivot() const noexcept { return pivot_; }

    // World-space eye position in metres for line-of-sight tests.
    [[nodiscard]] std::array<double, 3> eye() const noexcept
    {
        const auto back = basis()[2];
        return {pivot_[0] + back[0] * distance_, pivot_[1] + back[1] * distance_, pivot_[2] + back[2] * distance_};
    }

    // Absolute yaw around +Y and elevation in radians, distance in metres.
    // Clamp elevation and distance to the same limits as interactive orbit.
    [[nodiscard]] bool setOrbit(double yaw, double pitch, double distance) noexcept
    {
        if (!std::isfinite(yaw) || !std::isfinite(pitch) || !std::isfinite(distance) || distance <= 0.0) {
            return false;
        }
        constexpr double pitchLimit = std::numbers::pi_v<double> / 2.0 - 0.05;
        yaw = std::remainder(yaw, 2.0 * std::numbers::pi_v<double>);
        pitch = std::clamp(pitch, -pitchLimit, pitchLimit);
        distance = std::clamp(distance, minDistance, maxDistance);
        const bool changed = yaw != yaw_ || pitch != pitch_ || distance != distance_;
        yaw_ = yaw;
        pitch_ = pitch;
        distance_ = distance;
        return changed;
    }

    [[nodiscard]] bool orbit(double dxPixels, double dyPixels) noexcept
    {
        constexpr double radiansPerPixel = 0.006;
        return setOrbit(yaw_ - dxPixels * radiansPerPixel, pitch_ + dyPixels * radiansPerPixel, distance_);
    }

    // Pointer displacement and viewport height use the same pixel units. A
    // point on the pivot plane moves by exactly the pointer displacement.
    [[nodiscard]] bool pan(double dxPixels, double dyPixels, double viewportHeightPixels) noexcept
    {
        if (!std::isfinite(dxPixels) || !std::isfinite(dyPixels) || !std::isfinite(viewportHeightPixels) ||
            viewportHeightPixels <= 0.0 || (dxPixels == 0.0 && dyPixels == 0.0)) {
            return false;
        }
        const auto axes = basis();
        const double metresPerPixel = 2.0 * distance_ * std::tan(static_cast<double>(fovRadians) / 2.0) /
                                      viewportHeightPixels;
        const double horizontal = dxPixels * metresPerPixel;
        const double vertical = dyPixels * metresPerPixel;
        Vector next = pivot_;
        for (std::size_t axis = 0; axis < next.size(); ++axis) {
            next[axis] += vertical * axes[1][axis] - horizontal * axes[0][axis];
        }
        return setPivot(next);
    }

    // Positive wheel steps approach the pivot. The dolly distance stays between
    // 0.25 and 400 metres so the pivot remains between the clipping planes.
    [[nodiscard]] bool zoom(double steps) noexcept
    {
        if (!std::isfinite(steps) || steps == 0.0) {
            return false;
        }
        constexpr double dollyPerStep = 0.18;
        const double factor = std::exp(std::clamp(-steps * dollyPerStep, -32.0, 32.0));
        return setOrbit(yaw_, pitch_, distance_ * factor);
    }

    // Moves the orbit centre, preserving angle and dolly distance. Coordinates
    // beyond ±10 km are rejected to retain useful precision at minimum zoom.
    [[nodiscard]] bool frame(const std::array<float, 3>& pivotMetres) noexcept
    {
        return setPivot({pivotMetres[0], pivotMetres[1], pivotMetres[2]});
    }

    // Fits a world-space bounding sphere to the narrower viewport field of view.
    [[nodiscard]] bool frameSphere(const std::array<float, 3>& centre, double radius, double aspect) noexcept
    {
        if (!std::isfinite(radius) || radius < 0.0 || !std::isfinite(aspect) || aspect <= 0.0) {
            return false;
        }
        const auto vertical = static_cast<double>(fovRadians) / 2.0;
        const auto halfFov = std::min(vertical, std::atan(std::tan(vertical) * aspect));
        if (halfFov <= 0.0) {
            return false;
        }
        return fit(centre, radius / std::sin(halfFov) * framePadding + nearMetres);
    }

    // Fit a world-space box at the current orbit, within the interactive dolly limits.
    [[nodiscard]] bool frameBox(const SceneBox& box, double aspect) noexcept
    {
        if (!std::isfinite(aspect) || aspect <= 0 ||
            std::ranges::any_of(box.halfExtents, [](double e) { return !std::isfinite(e) || e < 0; })) return false;
        const auto axes = basis();
        const auto tangent = std::tan(static_cast<double>(fovRadians) / 2.0);
        double distance = 0;
        for (unsigned corner = 0; corner < 8; ++corner) {
            Vector offset{};
            for (unsigned axis = 0; axis < 3; ++axis) {
                offset[axis] = (corner & (1u << axis)) ? box.halfExtents[axis] : -box.halfExtents[axis];
            }
            // A corner closer to the eye needs its own perspective depth allowance.
            const double required = std::max(std::abs(dot(offset, axes[0])) / aspect,
                                             std::abs(dot(offset, axes[1]))) / tangent;
            distance = std::max(distance, dot(offset, axes[2]) + framePadding * required);
        }
        return fit(box.centre, distance + nearMetres);
    }

    // Maps world positions directly to Vulkan clip coordinates (column-major,
    // column vectors). Throws std::invalid_argument for an invalid or
    // unrepresentable width/height aspect ratio.
    [[nodiscard]] std::array<float, 16> viewProjection(float aspect) const
    {
        constexpr float farMetres = 1000.0f;
        const auto projection = perspectiveProjection(fovRadians, aspect, nearMetres, farMetres);
        const auto axes = basis();
        const std::array view{
            axes[0][0], axes[1][0], axes[2][0], 0.0,
            axes[0][1], axes[1][1], axes[2][1], 0.0,
            axes[0][2], axes[1][2], axes[2][2], 0.0,
            -dot(axes[0], pivot_), -dot(axes[1], pivot_), -dot(axes[2], pivot_) - distance_, 1.0,
        };
        std::array<float, 16> result{};
        for (std::size_t column = 0; column < 4; ++column) {
            for (std::size_t row = 0; row < 4; ++row) {
                double value = 0.0;
                for (std::size_t axis = 0; axis < 4; ++axis) {
                    value += static_cast<double>(projection[axis * 4 + row]) * view[column * 4 + axis];
                }
                if (std::abs(value) > std::numeric_limits<float>::max()) {
                    throw std::invalid_argument{"Editor view projection coefficient is out of float range"};
                }
                result[column * 4 + row] = static_cast<float>(value);
            }
        }
        return result;
    }

private:
    using Vector = std::array<double, 3>;

    [[nodiscard]] bool fit(const std::array<float, 3>& centre, double distance) noexcept
    {
        const Vector pivot{centre[0], centre[1], centre[2]};
        const auto clamped = std::clamp(distance, minDistance, maxDistance);
        if (pivot != pivot_) {
            if (!setPivot(pivot)) return false;
        } else if (clamped == distance_) {
            return false;
        }
        distance_ = clamped;
        return true;
    }
    // Camera right, up, and back expressed in world coordinates.
    [[nodiscard]] std::array<Vector, 3> basis() const noexcept
    {
        const auto sinYaw = std::sin(yaw_);
        const auto cosYaw = std::cos(yaw_);
        const auto sinPitch = std::sin(pitch_);
        const auto cosPitch = std::cos(pitch_);
        return {{
            {cosYaw, 0.0, -sinYaw},
            {-sinYaw * sinPitch, cosPitch, -cosYaw * sinPitch},
            {sinYaw * cosPitch, sinPitch, cosYaw * cosPitch},
        }};
    }

    [[nodiscard]] static double dot(const Vector& first, const Vector& second) noexcept
    {
        return first[0] * second[0] + first[1] * second[1] + first[2] * second[2];
    }

    [[nodiscard]] bool setPivot(const Vector& next) noexcept
    {
        constexpr double limit = 10'000.0;
        if (next == pivot_ || !std::ranges::all_of(next, [](double component) {
                return component >= -limit && component <= limit;
            })) {
            return false;
        }
        pivot_ = next;
        return true;
    }

    static constexpr float fovRadians = std::numbers::pi_v<float> / 3.0f;
    static constexpr float nearMetres = 0.1f;
    static constexpr double framePadding = 1.12;
    static constexpr double minDistance = 0.25;
    static constexpr double maxDistance = 400.0;
    Vector pivot_{};
    double yaw_{};
    double pitch_ = 0.28;
    double distance_ = 6.0;
};

} // namespace kinetik::rendering
