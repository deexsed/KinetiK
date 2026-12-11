#pragma once

#include "translate_gizmo.hpp"

namespace kinetik::studio {

struct ScaleHandleBox {
    WorldPoint minimum;
    WorldPoint maximum;
};

[[nodiscard]] inline ScaleHandleBox scaleHandleBox(const TranslateHandle& handle, double radius) noexcept
{
    ScaleHandleBox box;
    for (std::size_t axis = 0; axis < handle.end.size(); ++axis) {
        box.minimum[axis] = handle.end[axis] - radius;
        box.maximum[axis] = handle.end[axis] + radius;
    }
    return box;
}

[[nodiscard]] inline double scaleHandleRadius(const TranslateHandle& handle) noexcept
{
    return std::max(0.02, 0.065 * detail::worldDistance(handle.start, handle.end));
}

[[nodiscard]] inline std::optional<TranslateHandle> pickScaleHandle(
    const std::array<std::optional<TranslateHandle>, 3>& handles, const std::array<float, 16>& clipFromWorld,
    double width, double height, const ScreenPoint& pointer) noexcept
{
    constexpr double padding = 4.0;
    constexpr std::array<std::array<std::size_t, 4>, 6> faces{{
        {0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5},
    }};
    if (!detail::finite(pointer) || !std::isfinite(width) || !std::isfinite(height) || width <= 0.0 || height <= 0.0) {
        return std::nullopt;
    }
    std::optional<TranslateHandle> best;
    auto closest = std::numeric_limits<double>::infinity();
    auto frontmost = std::numeric_limits<double>::infinity();
    bool bestInside = false;
    for (const auto& handle : handles) {
        if (!handle) {
            continue;
        }
        const auto box = scaleHandleBox(*handle, scaleHandleRadius(*handle));
        std::array<ScreenPoint, 8> corners;
        bool projected = true;
        for (std::size_t vertex = 0; vertex < corners.size(); ++vertex) {
            WorldPoint world;
            for (std::size_t axis = 0; axis < world.size(); ++axis) {
                world[axis] = (vertex & (std::size_t{1} << axis)) ? box.maximum[axis] : box.minimum[axis];
            }
            const auto clip = detail::clipPoint(clipFromWorld, world);
            if (!detail::visibleDepth(clip)) {
                projected = false;
                break;
            }
            corners[vertex] = detail::screenPoint(clip, {width / 2.0, height / 2.0});
        }
        if (!projected) {
            continue;
        }

        bool nearEdge = false;
        bool inside = false;
        for (const auto& face : faces) {
            bool positive = false;
            bool negative = false;
            for (std::size_t edge = 0; edge < face.size(); ++edge) {
                const auto& start = corners[face[edge]];
                const auto& end = corners[face[(edge + 1) % face.size()]];
                const auto side = detail::offset(end, start);
                const auto offset = detail::offset(pointer, start);
                const auto cross = side[0] * offset[1] - side[1] * offset[0];
                positive |= cross > 0.0;
                negative |= cross < 0.0;
                nearEdge |= detail::segmentDistance(pointer, start, end) <= padding;
            }
            if (positive != negative) {
                inside = true;
                break;
            }
        }
        if (!inside && !nearEdge) {
            continue;
        }
        const auto distance = detail::length(detail::offset(pointer, handle->screenEnd));
        const auto endClip = detail::clipPoint(clipFromWorld, handle->end);
        const auto depth = endClip[2] / endClip[3];
        const auto priority = inside ? std::array{depth, distance} : std::array{distance, depth};
        const auto bestPriority = inside ? std::array{frontmost, closest} : std::array{closest, frontmost};
        if (!best || (inside && !bestInside) || (inside == bestInside && priority < bestPriority)) {
            best = handle;
            closest = distance;
            frontmost = depth;
            bestInside = inside;
        }
    }
    return best;
}

// Handle directions exclude the entity's own signed scale. The far side along
// that direction therefore switches the local face for a mirrored entity.
[[nodiscard]] inline double scaleAnchor(const std::optional<std::array<double, 2>>& bounds, double scale) noexcept
{
    return bounds ? (*bounds)[scale < 0.0 ? 1 : 0] : 0.0;
}

} // namespace kinetik::studio
