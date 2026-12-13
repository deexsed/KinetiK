#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kinetik::studio {

// Inputs are borrowed for one selection query and kept in scene draw order.
struct ScenePickInstance {
    const serialization::Mesh& mesh;
    const std::array<double, 16>& worldFromModel;
    const core::Uuid& entity;
};

namespace scene_pick_detail {

using Plane = std::array<double, 4>;
using ClipPoint = std::array<double, 4>;
using Point = std::array<float, 3>;

struct Bounds {
    Point minimum;
    Point maximum;
};

[[nodiscard]] inline Bounds meshBounds(const serialization::Mesh& mesh) noexcept
{
    Bounds result{mesh.vertices.front().position, mesh.vertices.front().position};
    for (const auto& vertex : mesh.vertices) {
        for (std::size_t axis = 0; axis < vertex.position.size(); ++axis) {
            result.minimum[axis] = std::min(result.minimum[axis], vertex.position[axis]);
            result.maximum[axis] = std::max(result.maximum[axis], vertex.position[axis]);
        }
    }
    return result;
}

[[nodiscard]] inline Plane subtract(const Plane& first, const Plane& second, double factor) noexcept
{
    Plane result;
    for (std::size_t column = 0; column < result.size(); ++column) {
        result[column] = first[column] - factor * second[column];
    }
    return result;
}

[[nodiscard]] inline std::pair<double, double> range(const Plane& plane, const Bounds& bounds) noexcept
{
    auto low = plane[3];
    auto high = low;
    for (std::size_t axis = 0; axis < bounds.minimum.size(); ++axis) {
        const double first = plane[axis] * bounds.minimum[axis];
        const double second = plane[axis] * bounds.maximum[axis];
        low += std::min(first, second);
        high += std::max(first, second);
    }
    return {low, high};
}

[[nodiscard]] inline double evaluate(const Plane& plane, const Point& point) noexcept
{
    return plane[3] + plane[0] * point[0] + plane[1] * point[1] + plane[2] * point[2];
}

[[nodiscard]] inline std::optional<std::array<Plane, 4>> clipPlanes(
    const std::array<float, 16>& clipFromWorld, const std::array<double, 16>& worldFromModel,
    const std::array<double, 2>& pointer) noexcept
{
    std::array<Plane, 4> rows{};
    for (std::size_t row = 0; row < rows.size(); ++row) {
        for (std::size_t column = 0; column < rows[row].size(); ++column) {
            double value = 0.0;
            for (std::size_t axis = 0; axis < rows.size(); ++axis) {
                value += clipFromWorld[4 * axis + row] * worldFromModel[4 * column + axis];
            }
            if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
                return std::nullopt;
            }
            rows[row][column] = static_cast<float>(value);
        }
    }
    // A hit lies on the two planes x = pointer.x * w and y = pointer.y * w.
    rows[0] = subtract(rows[0], rows[3], pointer[0]);
    rows[1] = subtract(rows[1], rows[3], pointer[1]);
    return rows;
}

[[nodiscard]] inline bool boundsMayHit(const std::array<Plane, 4>& planes, const Bounds& bounds, double nearest) noexcept
{
    const auto [left, right] = range(planes[0], bounds);
    const auto [top, bottom] = range(planes[1], bounds);
    return left <= 0.0 && right >= 0.0 && top <= 0.0 && bottom >= 0.0 &&
           range(planes[2], bounds).second >= 0.0 &&
           range(subtract(planes[2], planes[3], nearest), bounds).first < 0.0;
}

[[nodiscard]] inline double triangleDepth(const ClipPoint& a, const ClipPoint& b, const ClipPoint& c,
                                           double nearest) noexcept
{
    if (a[2] >= nearest * a[3] && b[2] >= nearest * b[3] && c[2] >= nearest * c[3]) {
        return nearest;
    }
    // A null vector of the two coplanarity equations gives the triangle's
    // barycentric weights at the ray. Valid weights have the same sign.
    const std::array weights{b[0] * c[1] - b[1] * c[0], c[0] * a[1] - c[1] * a[0], a[0] * b[1] - a[1] * b[0]};
    const auto [lowest, highest] = std::ranges::minmax(weights);
    if (lowest < 0.0 && highest > 0.0) {
        return nearest;
    }
    const auto sum = weights[0] + weights[1] + weights[2];
    if (sum == 0.0) {
        return nearest;
    }
    const auto clipW = (a[3] * weights[0] + b[3] * weights[1] + c[3] * weights[2]) / sum;
    const auto clipZ = (a[2] * weights[0] + b[2] * weights[1] + c[2] * weights[2]) / sum;
    return clipW > 0.0 && clipZ >= 0.0 && clipZ < clipW
        ? std::min(nearest, static_cast<double>(static_cast<float>(clipZ / clipW))) : nearest;
}

[[nodiscard]] inline double meshDepth(const serialization::Mesh& mesh, const std::array<Plane, 4>& planes,
                                       double nearest)
{
    std::vector<ClipPoint> projected;
    projected.reserve(mesh.vertices.size());
    for (const auto& vertex : mesh.vertices) {
        const auto& p = vertex.position;
        projected.push_back({evaluate(planes[0], p), evaluate(planes[1], p),
                             evaluate(planes[2], p), evaluate(planes[3], p)});
    }
    // Pick authored geometry once, independent of preview distance.
    for (const auto& primitive : mesh.primitives) {
        const auto end = std::size_t{primitive.firstIndex} + primitive.indexCount;
        if (end > mesh.indices.size()) {
            continue;
        }
        for (std::size_t i = primitive.firstIndex; i + 2 < end; i += 3) {
            const auto a = mesh.indices[i];
            const auto b = mesh.indices[i + 1];
            const auto c = mesh.indices[i + 2];
            if (std::max({a, b, c}) < projected.size()) {
                nearest = triangleDepth(projected[a], projected[b], projected[c], nearest);
            }
        }
    }
    return nearest;
}

} // namespace scene_pick_detail

// Matches the renderer's perspective, top-left viewport coordinates and depth
// range [0, 1). Coplanar hits keep draw order, and both windings are selectable.
[[nodiscard]] inline std::optional<core::Uuid> pickSceneMesh(
    std::span<const ScenePickInstance> instances, const std::array<float, 16>& clipFromWorld,
    double width, double height, const std::array<double, 2>& pointer)
{
    if (!(width > 0.0 && height > 0.0 && pointer[0] >= 0.0 && pointer[0] < width &&
          pointer[1] >= 0.0 && pointer[1] < height)) {
        return std::nullopt;
    }

    const std::array normalized{2.0 * (pointer[0] / width) - 1.0, 2.0 * (pointer[1] / height) - 1.0};
    std::map<const serialization::Mesh*, scene_pick_detail::Bounds> bounds;
    std::optional<core::Uuid> selected;
    auto nearest = 1.0;
    for (const auto& instance : instances) {
        if (instance.mesh.vertices.empty() || instance.mesh.indices.size() < 3) {
            continue;
        }
        const auto planes = scene_pick_detail::clipPlanes(clipFromWorld, instance.worldFromModel, normalized);
        if (!planes) {
            continue;
        }
        const auto [box, inserted] = bounds.try_emplace(&instance.mesh);
        if (inserted) {
            box->second = scene_pick_detail::meshBounds(instance.mesh);
        }
        if (scene_pick_detail::boundsMayHit(*planes, box->second, nearest)) {
            const auto depth = scene_pick_detail::meshDepth(instance.mesh, *planes, nearest);
            if (depth < nearest) {
                selected = instance.entity;
                nearest = depth;
            }
        }
    }
    return selected;
}

} // namespace kinetik::studio
