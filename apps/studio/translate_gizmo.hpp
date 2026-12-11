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
using GizmoAxes = std::array<WorldPoint, 3>;

inline constexpr GizmoAxes worldGizmoAxes{{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};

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
inline constexpr double gizmoHitRadiusPixels = 8.0;

using ClipPoint = std::array<double, 4>;

template <std::size_t Size>
[[nodiscard]] inline bool finite(const std::array<double, Size>& values) noexcept
{
    return std::ranges::all_of(values, [](double value) { return std::isfinite(value); });
}

[[nodiscard]] inline double length(const ScreenPoint& vector) noexcept
{
    return std::hypot(vector[0], vector[1]);
}

[[nodiscard]] inline double worldDistance(const WorldPoint& first, const WorldPoint& second) noexcept
{
    return std::hypot(first[0] - second[0], first[1] - second[1], first[2] - second[2]);
}

[[nodiscard]] inline bool representableWorldPoint(const WorldPoint& point) noexcept
{
    return std::ranges::all_of(point, [](double coordinate) {
        return std::abs(coordinate) <= std::numeric_limits<float>::max();
    });
}

[[nodiscard]] inline ScreenPoint offset(const ScreenPoint& end, const ScreenPoint& start) noexcept
{
    return {end[0] - start[0], end[1] - start[1]};
}

[[nodiscard]] inline double dot(const ScreenPoint& first, const ScreenPoint& second) noexcept
{
    return first[0] * second[0] + first[1] * second[1];
}

[[nodiscard]] inline double segmentDistance(const ScreenPoint& pointer, const ScreenPoint& start,
                                           const ScreenPoint& end, double originOffset = 0.0) noexcept
{
    const auto direction = offset(end, start);
    const double segmentLength = length(direction);
    if (!std::isfinite(segmentLength) || segmentLength <= originOffset) {
        return std::numeric_limits<double>::infinity();
    }
    const ScreenPoint unit{direction[0] / segmentLength, direction[1] / segmentLength};
    const auto relative = offset(pointer, start);
    const double along = std::clamp(dot(relative, unit), originOffset, segmentLength);
    return length({relative[0] - unit[0] * along, relative[1] - unit[1] * along});
}

[[nodiscard]] inline ClipPoint clipPoint(const std::array<float, 16>& matrix, const WorldPoint& world,
                                         double homogeneousCoordinate = 1.0) noexcept
{
    ClipPoint result{};
    for (std::size_t row = 0; row < result.size(); ++row) {
        result[row] = matrix[row] * world[0] + matrix[4 + row] * world[1] +
                      matrix[8 + row] * world[2] + matrix[12 + row] * homogeneousCoordinate;
    }
    return result;
}

[[nodiscard]] inline bool visibleDepth(const ClipPoint& clip) noexcept
{
    return finite(clip) && clip[3] > 0.0 && clip[2] >= 0.0 && clip[2] <= clip[3];
}

[[nodiscard]] inline ScreenPoint screenPoint(const ClipPoint& clip,
                                              const ScreenPoint& halfViewport) noexcept
{
    return {(clip[0] / clip[3] + 1.0) * halfViewport[0],
            (clip[1] / clip[3] + 1.0) * halfViewport[1]};
}

[[nodiscard]] inline ScreenPoint screenDerivative(const ClipPoint& center, const ClipPoint& direction,
                                                   const ScreenPoint& halfViewport) noexcept
{
    ScreenPoint derivative{};
    for (std::size_t dimension = 0; dimension < derivative.size(); ++dimension) {
        derivative[dimension] = (direction[dimension] - center[dimension] / center[3] * direction[3]) /
                                center[3] * halfViewport[dimension];
    }
    return derivative;
}

[[nodiscard]] inline std::optional<double> gizmoWorldExtent(const ClipPoint& center, const ScreenPoint& halfViewport,
                                                            const std::array<ClipPoint, 3>& clipDirections) noexcept
{
    if (!finite(halfViewport) || halfViewport[0] <= 0.0 || halfViewport[1] <= 0.0 ||
        !visibleDepth(center) || std::abs(center[0]) > center[3] || std::abs(center[1]) > center[3]) {
        return std::nullopt;
    }
    double pixelsPerMetre = 0.0;
    for (const auto& axis : clipDirections) {
        const double speed = length(screenDerivative(center, axis, halfViewport));
        if (!std::isfinite(speed)) {
            return std::nullopt;
        }
        pixelsPerMetre = std::max(pixelsPerMetre, speed);
    }
    if (pixelsPerMetre <= 0.0) {
        return std::nullopt;
    }
    const double extent = translateHandlePixels / pixelsPerMetre;
    return std::isfinite(extent) && extent > 0.0 ? std::optional{extent} : std::nullopt;
}

[[nodiscard]] inline std::array<ClipPoint, 3> clipAxes(const std::array<float, 16>& matrix,
                                                      const GizmoAxes& axes) noexcept
{
    return {clipPoint(matrix, axes[0], 0.0), clipPoint(matrix, axes[1], 0.0), clipPoint(matrix, axes[2], 0.0)};
}

} // namespace detail

// Projects normalized axes with Vulkan depth [0, 1] and top-left screen coordinates.
// Screen coordinates use logical viewport pixels. Missing entries cannot be rendered or picked.
[[nodiscard]] inline std::array<std::optional<TranslateHandle>, 3> translationHandles(
    const std::array<float, 16>& clipFromWorld, const WorldPoint& center, const GizmoAxes& axes,
    double viewportWidth, double viewportHeight) noexcept
{
    std::array<std::optional<TranslateHandle>, 3> handles{};
    const ScreenPoint halfViewport{viewportWidth / 2.0, viewportHeight / 2.0};
    if (!detail::representableWorldPoint(center)) {
        return handles;
    }
    const auto startClip = detail::clipPoint(clipFromWorld, center);
    const auto extent = detail::gizmoWorldExtent(startClip, halfViewport, detail::clipAxes(clipFromWorld, axes));
    if (!extent) {
        return handles;
    }

    const auto screenStart = detail::screenPoint(startClip, halfViewport);
    if (!detail::finite(screenStart)) {
        return handles;
    }

    for (std::size_t axis = 0; axis < handles.size(); ++axis) {
        auto end = center;
        for (std::size_t dimension = 0; dimension < end.size(); ++dimension) {
            end[dimension] += axes[axis][dimension] * *extent;
        }
        const auto endClip = detail::clipPoint(clipFromWorld, end);
        if (!detail::representableWorldPoint(end) || !detail::visibleDepth(endClip)) {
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

[[nodiscard]] inline std::array<std::optional<TranslateHandle>, 3> translationHandles(
    const std::array<float, 16>& clipFromWorld, const WorldPoint& center,
    double viewportWidth, double viewportHeight) noexcept
{
    return translationHandles(clipFromWorld, center, worldGizmoAxes, viewportWidth, viewportHeight);
}

// Chooses the closest axis within eight logical pixels, outside the shared origin.
[[nodiscard]] inline std::optional<TranslateHandle> pickTranslationHandle(
    const std::array<std::optional<TranslateHandle>, 3>& handles, const ScreenPoint& pointer) noexcept
{
    constexpr double originRadius = 10.0;
    std::optional<TranslateHandle> selected;
    if (!detail::finite(pointer)) {
        return selected;
    }
    double nearest = detail::gizmoHitRadiusPixels;
    for (const auto& handle : handles) {
        if (!handle || detail::length(detail::offset(pointer, handle->screenStart)) < originRadius) {
            continue;
        }
        if (detail::length(detail::offset(handle->screenEnd, handle->screenStart)) < detail::minTranslateHandlePixels) {
            continue;
        }
        const double distance = detail::segmentDistance(pointer, handle->screenStart, handle->screenEnd, originRadius);
        if (distance < nearest) {
            nearest = distance;
            selected = handle;
        }
    }
    return selected;
}

// Returns signed displacement in metres along the handle. Snap requires a positive world axis
// and rounds the absolute target coordinate.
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
    const double extent = detail::worldDistance(handle.end, handle.start);
    if (!std::isfinite(segmentLength) || segmentLength < detail::minTranslateHandlePixels ||
        !std::isfinite(extent) || extent <= 0.0) {
        return std::nullopt;
    }
    if (snapStep && (handle.end[handle.axis] <= handle.start[handle.axis] ||
                     handle.end[(handle.axis + 1) % 3] != handle.start[(handle.axis + 1) % 3] ||
                     handle.end[(handle.axis + 2) % 3] != handle.start[(handle.axis + 2) % 3])) {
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

// One handle length doubles the scale. A positive factor preserves the sign of a local scale.
[[nodiscard]] inline std::optional<double> scaleFactor(const TranslateHandle& handle, const ScreenPoint& pressed,
                                                        const ScreenPoint& current) noexcept
{
    const auto delta = translationDelta(handle, pressed, current, std::nullopt);
    if (!delta) {
        return std::nullopt;
    }
    return std::clamp(1.0 + *delta / detail::worldDistance(handle.end, handle.start), 0.01, 100.0);
}

} // namespace kinetik::studio
