#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace kinetik::rendering {

// Retain room for editor guides alongside a full map of box colliders and local debris.
inline constexpr std::size_t debugBoxVertices = 24;
inline constexpr std::size_t maxCosmeticDebris = 256;
inline constexpr std::size_t maxDebugVertices = 2048 + (4096 + maxCosmeticDebris) * debugBoxVertices;

// Rotate by q * p * inverse(q), compensating for float rounding in a validated unit quaternion.
template <typename T>
inline std::array<double, 3> rotateOffset(const std::array<float, 4>& rotation,
                                          const std::array<T, 3>& offset) noexcept
{
    const double i = rotation[0], j = rotation[1], k = rotation[2], w = rotation[3];
    const auto cross = [=](const auto& p) {
        return std::array{j * p[2] - k * p[1], k * p[0] - i * p[2], i * p[1] - j * p[0]};
    };
    const auto first = cross(offset);
    const auto second = cross(first);
    const auto scale = 2.0 / (i * i + j * j + k * k + w * w);
    std::array<double, 3> result;
    for (std::size_t axis = 0; axis < result.size(); ++axis) {
        result[axis] = offset[axis] + scale * (w * first[axis] + second[axis]);
    }
    return result;
}

struct DebugVertex {
    std::array<float, 3> position;
    std::array<float, 4> colorLinear;
};

static_assert(std::is_standard_layout_v<DebugVertex> && std::is_trivially_copyable_v<DebugVertex>);
static_assert(offsetof(DebugVertex, colorLinear) == 12 && sizeof(DebugVertex) == 28);

// Stores independent line pairs with positions in metres and linear RGBA in [0, 1].
// Access and mutation must be serialized by the caller. Views are borrowed until clear or mutation.
// Storage grows on demand and is reused across frames. Allocation failure propagates.
class DebugDraw final {
    using Position = std::array<float, 3>;
    using Corners = std::array<Position, 8>;

public:
    // Returns false for invalid input or insufficient capacity, leaving the batch untouched.
    [[nodiscard]] bool line(const std::array<float, 3>& from, const std::array<float, 3>& to,
                            const std::array<float, 4>& colorLinear)
    {
        if (maxDebugVertices - storage_.size() < 2 || !finite(from) || !finite(to) || !validColor(colorLinear)) {
            return false;
        }
        storage_.insert(storage_.end(), {{from, colorLinear}, {to, colorLinear}});
        return true;
    }

    // Adds the twelve edges of an axis-aligned box. Each extent must be strictly positive.
    // Returns false for invalid input or insufficient capacity, leaving the batch untouched.
    [[nodiscard]] bool box(const std::array<float, 3>& min, const std::array<float, 3>& max,
                           const std::array<float, 4>& colorLinear)
    {
        if (!finite(min) || !finite(max) || min[0] >= max[0] || min[1] >= max[1] || min[2] >= max[2]) {
            return false;
        }
        return appendBox(corners(min, max), colorLinear);
    }

    // World-space centre, positive half-extents in metres and unit XYZW rotation.
    // Rejects invalid input, overflow or capacity failure without adding partial edges.
    [[nodiscard]] bool orientedBox(const Position& center, const Position& halfExtents,
                                   const std::array<float, 4>& rotation, const std::array<float, 4>& colorLinear)
    {
        const auto points = orientedCorners(center, halfExtents, rotation);
        return points && appendBox(*points, colorLinear);
    }

    [[nodiscard]] static std::optional<Corners> orientedCorners(const Position& center, const Position& halfExtents,
                                                                const std::array<float, 4>& rotation) noexcept
    {
        double normSquared = 0;
        for (const double value : rotation) {
            normSquared += value * value;
        }
        if (!(std::abs(normSquared - 1.0) <= 1e-6) || !finite(center) || !finite(halfExtents) ||
            std::ranges::any_of(halfExtents, [](float value) { return value <= 0; })) {
            return std::nullopt;
        }
        const auto& [x, y, z] = halfExtents;
        auto points = corners({-x, -y, -z}, halfExtents);
        for (auto& point : points) {
            const auto rotated = rotateOffset(rotation, point);
            for (std::size_t axis = 0; axis < point.size(); ++axis) {
                const auto world = center[axis] + rotated[axis];
                if (std::abs(world) > std::numeric_limits<float>::max()) {
                    return std::nullopt;
                }
                point[axis] = static_cast<float>(world);
            }
        }
        return points;
    }

    [[nodiscard]] std::span<const DebugVertex> vertices() const noexcept { return storage_; }

    void clear() noexcept { storage_.clear(); }

private:
    static Corners corners(const Position& min, const Position& max) noexcept
    {
        return {{
            min,
            {max[0], min[1], min[2]},
            {max[0], max[1], min[2]},
            {min[0], max[1], min[2]},
            {min[0], min[1], max[2]},
            {max[0], min[1], max[2]},
            max,
            {min[0], max[1], max[2]},
        }};
    }

    bool appendBox(const Corners& points, const std::array<float, 4>& colorLinear)
    {
        constexpr std::array<std::size_t, debugBoxVertices> indices{
            0, 1, 1, 2, 2, 3, 3, 0,
            4, 5, 5, 6, 6, 7, 7, 4,
            0, 4, 1, 5, 2, 6, 3, 7};
        if (maxDebugVertices - storage_.size() < indices.size() || !validColor(colorLinear)) {
            return false;
        }
        std::array<DebugVertex, indices.size()> vertices;
        std::ranges::transform(indices, vertices.begin(), [&](auto index) {
            return DebugVertex{points[index], colorLinear};
        });
        storage_.insert(storage_.end(), vertices.begin(), vertices.end());
        return true;
    }

    static bool finite(const std::array<float, 3>& position) noexcept
    {
        return std::ranges::all_of(position, [](float value) { return std::isfinite(value); });
    }

    static bool validColor(const std::array<float, 4>& colorLinear) noexcept
    {
        return std::ranges::all_of(colorLinear, [](float value) { return value >= 0.0f && value <= 1.0f; });
    }

    std::vector<DebugVertex> storage_;
};

} // namespace kinetik::rendering
