#pragma once

#include "translate_gizmo.hpp"

#include <numbers>

namespace kinetik::studio {

struct RotateHandle {
    std::size_t axis;
    WorldPoint center;
    WorldPoint tangent;
    WorldPoint bitangent;
    double radius;
    std::array<WorldPoint, 49> points;
    std::array<ScreenPoint, 49> screenPoints;
    ScreenPoint halfViewport;
    detail::ClipPoint centerClip;
    detail::ClipPoint tangentClip;
    detail::ClipPoint bitangentClip;
};

namespace detail {

[[nodiscard]] inline WorldPoint ringPoint(const RotateHandle& handle, double angle) noexcept
{
    auto point = handle.center;
    const double u = handle.radius * std::cos(angle);
    const double v = handle.radius * std::sin(angle);
    for (std::size_t axis = 0; axis < point.size(); ++axis) {
        point[axis] += handle.tangent[axis] * u + handle.bitangent[axis] * v;
    }
    return point;
}

[[nodiscard]] inline std::optional<double> rotationAngle(const RotateHandle& handle,
                                                         const ScreenPoint& pointer) noexcept
{
    if (!finite(pointer) || !finite(handle.halfViewport) || handle.halfViewport[0] <= 0.0 ||
        handle.halfViewport[1] <= 0.0 || !std::isfinite(handle.radius) || handle.radius <= 0.0) {
        return std::nullopt;
    }

    // Divide the homogeneous projection on the pointer ray and solve for the two plane coordinates.
    const double x = pointer[0] / handle.halfViewport[0] - 1.0;
    const double y = pointer[1] / handle.halfViewport[1] - 1.0;
    const double a = handle.tangentClip[0] - x * handle.tangentClip[3];
    const double b = handle.bitangentClip[0] - x * handle.bitangentClip[3];
    const double c = handle.tangentClip[1] - y * handle.tangentClip[3];
    const double d = handle.bitangentClip[1] - y * handle.bitangentClip[3];
    const double det = a * d - b * c;
    const double magnitude = std::max({std::abs(a), std::abs(b), std::abs(c), std::abs(d)});
    if (!std::isfinite(det) || std::abs(det) <= magnitude * magnitude * 1e-9) {
        return std::nullopt;
    }
    const double originX = x * handle.centerClip[3] - handle.centerClip[0];
    const double originY = y * handle.centerClip[3] - handle.centerClip[1];
    const double u = (originX * d - b * originY) / det;
    const double v = (a * originY - originX * c) / det;
    auto hit = handle.centerClip;
    for (std::size_t component = 0; component < hit.size(); ++component) {
        hit[component] += handle.tangentClip[component] * u + handle.bitangentClip[component] * v;
    }
    if (!visibleDepth(hit) || std::hypot(u, v) <= handle.radius * 1e-6) {
        return std::nullopt;
    }
    return std::atan2(v, u);
}

} // namespace detail

// A positive angle around axis i turns axis (i + 1) % 3 toward (i + 2) % 3 in local coordinates.
// A sheared or mirrored world basis projects the same local circle through its affine image.
[[nodiscard]] inline std::array<std::optional<RotateHandle>, 3> rotationHandles(
    const std::array<float, 16>& clipFromWorld, const WorldPoint& center, const GizmoAxes& axes,
    double viewportWidth, double viewportHeight) noexcept
{
    std::array<std::optional<RotateHandle>, 3> handles{};
    if (!detail::representableWorldPoint(center)) {
        return handles;
    }
    const ScreenPoint halfViewport{viewportWidth / 2.0, viewportHeight / 2.0};
    const auto centerClip = detail::clipPoint(clipFromWorld, center);
    const auto clipDirections = detail::clipAxes(clipFromWorld, axes);
    const auto radius = detail::gizmoWorldExtent(centerClip, halfViewport, clipDirections);
    if (!radius) {
        return handles;
    }

    for (std::size_t axis = 0; axis < handles.size(); ++axis) {
        const auto tangent = (axis + 1) % handles.size();
        const auto bitangent = (axis + 2) % handles.size();
        const auto u = detail::screenDerivative(centerClip, clipDirections[tangent], halfViewport);
        const auto v = detail::screenDerivative(centerClip, clipDirections[bitangent], halfViewport);
        const double longest = std::max(detail::length(u), detail::length(v));
        const double area = std::abs(u[0] * v[1] - u[1] * v[0]);
        // The two projected diameters must enclose enough area to pick a ring reliably.
        if (!std::isfinite(area) || area * *radius < longest * detail::gizmoHitRadiusPixels || longest <= 0.0) {
            continue;
        }

        RotateHandle ring{axis, center, axes[tangent], axes[bitangent], *radius, {}, {}, halfViewport,
                          centerClip, clipDirections[tangent], clipDirections[bitangent]};
        bool visible = true;
        for (std::size_t sample = 0; sample < ring.points.size() - 1; ++sample) {
            const double angle = 2.0 * std::numbers::pi * static_cast<double>(sample) /
                                 static_cast<double>(ring.points.size() - 1);
            const auto point = detail::ringPoint(ring, angle);
            const auto clip = detail::clipPoint(clipFromWorld, point);
            if (!detail::representableWorldPoint(point) || !detail::visibleDepth(clip)) {
                visible = false;
                break;
            }
            ring.points[sample] = point;
            ring.screenPoints[sample] = detail::screenPoint(clip, halfViewport);
            if (!detail::finite(ring.screenPoints[sample])) {
                visible = false;
                break;
            }
        }
        if (visible) {
            ring.points.back() = ring.points.front();
            ring.screenPoints.back() = ring.screenPoints.front();
            handles[axis] = ring;
        }
    }
    return handles;
}

[[nodiscard]] inline std::optional<RotateHandle> pickRotationHandle(
    const std::array<std::optional<RotateHandle>, 3>& handles, const ScreenPoint& pointer) noexcept
{
    const RotateHandle* selected = nullptr;
    double nearest = detail::gizmoHitRadiusPixels;
    if (!detail::finite(pointer)) {
        return std::nullopt;
    }
    for (const auto& handle : handles) {
        if (!handle) {
            continue;
        }
        double distance = detail::gizmoHitRadiusPixels;
        for (std::size_t i = 1; i < handle->screenPoints.size(); ++i) {
            distance = std::min(distance, detail::segmentDistance(pointer, handle->screenPoints[i - 1],
                                                                  handle->screenPoints[i]));
        }
        if (distance < nearest && detail::rotationAngle(*handle, pointer)) {
            nearest = distance;
            selected = &*handle;
        }
    }
    return selected ? std::optional{*selected} : std::nullopt;
}

// Returns the shortest angular displacement in radians, including across the atan2 seam.
[[nodiscard]] inline std::optional<double> rotationDelta(const RotateHandle& handle, const ScreenPoint& pressed,
                                                           const ScreenPoint& current) noexcept
{
    const auto start = detail::rotationAngle(handle, pressed);
    const auto end = detail::rotationAngle(handle, current);
    if (!start || !end) {
        return std::nullopt;
    }
    return std::remainder(*end - *start, 2.0 * std::numbers::pi);
}

[[nodiscard]] inline std::optional<WorldPoint> rotationPoint(const RotateHandle& handle,
                                                             const ScreenPoint& pointer) noexcept
{
    const auto angle = detail::rotationAngle(handle, pointer);
    if (!angle) {
        return std::nullopt;
    }
    return detail::ringPoint(handle, *angle);
}

} // namespace kinetik::studio
