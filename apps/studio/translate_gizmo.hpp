#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>

namespace kinetik::studio {

using WorldPoint = std::array<double, 3>;
using ScreenPoint = std::array<double, 2>;

struct TranslateHandle {
    std::size_t axis;
    WorldPoint start;
    WorldPoint end;
    ScreenPoint screenStart;
    ScreenPoint screenEnd;
    double clipWStart;
    double clipWEnd;
};

namespace detail {

inline constexpr double translateHandlePixels = 68.0;
inline constexpr double minTranslateHandlePixels = 14.0;

template <std::size_t Size>
[[nodiscard]] inline bool finite(const std::array<double, Size>& values) noexcept
{
    return std::ranges::all_of(values, [](double value) { return std::isfinite(value); });
}

[[nodiscard]] inline double length(const ScreenPoint& vector) noexcept
{
    return std::hypot(vector[0], vector[1]);
}

[[nodiscard]] inline ScreenPoint offset(const ScreenPoint& end, const ScreenPoint& start) noexcept
{
    return {end[0] - start[0], end[1] - start[1]};
}

[[nodiscard]] inline double dot(const ScreenPoint& first, const ScreenPoint& second) noexcept
{
    return first[0] * second[0] + first[1] * second[1];
}

[[nodiscard]] inline std::array<double, 4> clipPoint(const std::array<float, 16>& matrix,
                                                     const WorldPoint& world) noexcept
{
    std::array<double, 4> result{};
    for (std::size_t row = 0; row < result.size(); ++row) {
        result[row] = matrix[row] * world[0] + matrix[4 + row] * world[1] +
                      matrix[8 + row] * world[2] + matrix[12 + row];
    }
    return result;
}

[[nodiscard]] inline bool visibleDepth(const std::array<double, 4>& clip) noexcept
{
    return finite(clip) && clip[3] > 0.0 && clip[2] >= 0.0 && clip[2] <= clip[3];
}

[[nodiscard]] inline ScreenPoint screenPoint(const std::array<double, 4>& clip,
                                              const ScreenPoint& halfViewport) noexcept
{
    return {(clip[0] / clip[3] + 1.0) * halfViewport[0],
            (clip[1] / clip[3] + 1.0) * halfViewport[1]};
}

} // namespace detail

// Projects positive world axes with Vulkan depth [0, 1] and top-left screen coordinates.
// Screen coordinates use logical viewport pixels. Missing entries cannot be rendered or picked.
[[nodiscard]] inline std::array<std::optional<TranslateHandle>, 3> translationHandles(
    const std::array<float, 16>& clipFromWorld, const WorldPoint& center,
    double viewportWidth, double viewportHeight) noexcept
{
    std::array<std::optional<TranslateHandle>, 3> handles{};
    const ScreenPoint halfViewport{viewportWidth / 2.0, viewportHeight / 2.0};
    if (!detail::finite(halfViewport) || halfViewport[0] <= 0.0 || halfViewport[1] <= 0.0 ||
        !std::ranges::all_of(center, [](double coordinate) {
            return std::abs(coordinate) <= std::numeric_limits<float>::max();
        })) {
        return handles;
    }
    const auto startClip = detail::clipPoint(clipFromWorld, center);
    if (!detail::visibleDepth(startClip) || std::abs(startClip[0]) > startClip[3] ||
        std::abs(startClip[1]) > startClip[3]) {
        return handles;
    }

    const auto screenStart = detail::screenPoint(startClip, halfViewport);
    if (!detail::finite(screenStart)) {
        return handles;
    }

    double pixelsPerMetre = 0.0;
    for (std::size_t axis = 0; axis < handles.size(); ++axis) {
        const std::size_t column = 4 * axis;
        ScreenPoint derivative{};
        for (std::size_t dimension = 0; dimension < derivative.size(); ++dimension) {
            derivative[dimension] = (clipFromWorld[column + dimension] -
                startClip[dimension] / startClip[3] * clipFromWorld[column + 3]) /
                startClip[3] * halfViewport[dimension];
        }
        const double speed = detail::length(derivative);
        if (!std::isfinite(speed)) {
            return handles;
        }
        pixelsPerMetre = std::max(pixelsPerMetre, speed);
    }
    if (pixelsPerMetre <= 0.0) {
        return handles;
    }
    const double extent = detail::translateHandlePixels / pixelsPerMetre;
    if (!std::isfinite(extent) || extent <= 0.0) {
        return handles;
    }

    for (std::size_t axis = 0; axis < handles.size(); ++axis) {
        auto end = center;
        end[axis] += extent;
        const auto endClip = detail::clipPoint(clipFromWorld, end);
        if (std::abs(end[axis]) > std::numeric_limits<float>::max() || !detail::visibleDepth(endClip)) {
            continue;
        }
        const auto screenEnd = detail::screenPoint(endClip, halfViewport);
        const double screenLength = detail::length(detail::offset(screenEnd, screenStart));
        if (std::isfinite(screenLength) && screenLength >= detail::minTranslateHandlePixels) {
            handles[axis] = TranslateHandle{axis, center, end, screenStart, screenEnd, startClip[3], endClip[3]};
        }
    }
    return handles;
}

// Chooses the closest axis within eight logical pixels, outside the shared origin.
[[nodiscard]] inline std::optional<TranslateHandle> pickTranslationHandle(
    const std::array<std::optional<TranslateHandle>, 3>& handles, const ScreenPoint& pointer) noexcept
{
    constexpr double hitRadius = 8.0;
    constexpr double originRadius = 10.0;
    std::optional<TranslateHandle> selected;
    if (!detail::finite(pointer)) {
        return selected;
    }
    double nearest = hitRadius;
    for (const auto& handle : handles) {
        if (!handle || detail::length(detail::offset(pointer, handle->screenStart)) < originRadius) {
            continue;
        }
        const auto direction = detail::offset(handle->screenEnd, handle->screenStart);
        const double segmentLength = detail::length(direction);
        if (!std::isfinite(segmentLength) || segmentLength < detail::minTranslateHandlePixels) {
            continue;
        }
        const ScreenPoint unit{direction[0] / segmentLength, direction[1] / segmentLength};
        const auto relative = detail::offset(pointer, handle->screenStart);
        const double along = std::clamp(detail::dot(relative, unit), originRadius, segmentLength);
        const double distance = detail::length({relative[0] - unit[0] * along, relative[1] - unit[1] * along});
        if (distance < nearest) {
            nearest = distance;
            selected = handle;
        }
    }
    return selected;
}

// Returns displacement in metres on the original world axis. Snap rounds the absolute target coordinate.
// Invalid or singular input returns nullopt. A stationary pointer keeps the original coordinate.
[[nodiscard]] inline std::optional<double> translationDelta(
    const TranslateHandle& handle, const ScreenPoint& pressed, const ScreenPoint& current,
    std::optional<double> snapStep) noexcept
{
    if (handle.axis >= handle.start.size() || !detail::finite(pressed) || !detail::finite(current) ||
        !std::isfinite(handle.clipWStart) || !std::isfinite(handle.clipWEnd) ||
        handle.clipWStart <= 0.0 || handle.clipWEnd <= 0.0 ||
        (snapStep && (!std::isfinite(*snapStep) || *snapStep <= 0.0))) {
        return std::nullopt;
    }
    const auto direction = detail::offset(handle.screenEnd, handle.screenStart);
    const double segmentLength = detail::length(direction);
    const double extent = handle.end[handle.axis] - handle.start[handle.axis];
    if (!std::isfinite(segmentLength) || segmentLength < detail::minTranslateHandlePixels ||
        !std::isfinite(extent) || extent <= 0.0) {
        return std::nullopt;
    }
    const ScreenPoint unit{direction[0] / segmentLength, direction[1] / segmentLength};
    const double pressedAlong = detail::dot(detail::offset(pressed, handle.screenStart), unit);
    const double movement = detail::dot(detail::offset(current, pressed), unit);
    if (std::abs(movement) < 1e-6) {
        return 0.0;
    }

    const double maxW = std::max(handle.clipWStart, handle.clipWEnd);
    const double startW = handle.clipWStart / maxW;
    const double endW = handle.clipWEnd / maxW;
    const double pressedFraction = pressedAlong / segmentLength;
    const double movementFraction = movement / segmentLength;
    // The projected segment parameter s is t * endW / lerp(startW, endW, t).
    // Evaluate the difference of inverse parameters directly to avoid subtracting nearby values.
    const double wChange = startW - endW;
    const double pressedDenominator = endW + pressedFraction * wChange;
    const double currentDenominator = pressedDenominator + movementFraction * wChange;
    constexpr double poleTolerance = 1e-9;
    if (!std::isfinite(pressedDenominator) || !std::isfinite(currentDenominator) ||
        pressedDenominator <= poleTolerance || currentDenominator <= poleTolerance) {
        return std::nullopt;
    }
    double delta = extent * (movementFraction * startW / pressedDenominator) * endW / currentDenominator;
    if (snapStep) {
        const double origin = handle.start[handle.axis];
        delta = std::round((origin + delta) / *snapStep) * *snapStep - origin;
    }
    return std::isfinite(delta) ? std::optional{delta} : std::nullopt;
}

} // namespace kinetik::studio
