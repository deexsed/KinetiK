#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <type_traits>

namespace kinetik::rendering {

inline constexpr std::size_t maxDebugVertices = 2048;

struct DebugVertex {
    std::array<float, 3> position;
    std::array<float, 4> colorLinear;
};

static_assert(std::is_standard_layout_v<DebugVertex> && std::is_trivially_copyable_v<DebugVertex>);
static_assert(offsetof(DebugVertex, colorLinear) == 12 && sizeof(DebugVertex) == 28);

// Stores independent line pairs with positions in metres and linear RGBA in [0, 1].
// Access and mutation must be serialized by the caller. Views are borrowed until clear or mutation.
class DebugDraw final {
public:
    // Returns false for invalid input or insufficient capacity, leaving the batch untouched.
    [[nodiscard]] bool line(const std::array<float, 3>& from, const std::array<float, 3>& to,
                            const std::array<float, 4>& colorLinear) noexcept
    {
        if (maxDebugVertices - size_ < 2 || !finite(from) || !finite(to) || !validColor(colorLinear)) {
            return false;
        }
        appendLine(from, to, colorLinear);
        return true;
    }

    // Adds the twelve edges of an axis-aligned box. Each extent must be strictly positive.
    // Returns false for invalid input or insufficient capacity, leaving the batch untouched.
    [[nodiscard]] bool box(const std::array<float, 3>& min, const std::array<float, 3>& max,
                           const std::array<float, 4>& colorLinear) noexcept
    {
        constexpr std::array<std::array<std::size_t, 2>, 12> edges{{
            {0, 1}, {1, 2}, {2, 3}, {3, 0},
            {4, 5}, {5, 6}, {6, 7}, {7, 4},
            {0, 4}, {1, 5}, {2, 6}, {3, 7},
        }};
        if (maxDebugVertices - size_ < 2 * edges.size() || !finite(min) || !finite(max) ||
            min[0] >= max[0] || min[1] >= max[1] || min[2] >= max[2] || !validColor(colorLinear)) {
            return false;
        }

        const std::array<std::array<float, 3>, 8> corners{{
            min,
            {max[0], min[1], min[2]},
            {max[0], max[1], min[2]},
            {min[0], max[1], min[2]},
            {min[0], min[1], max[2]},
            {max[0], min[1], max[2]},
            max,
            {min[0], max[1], max[2]},
        }};
        for (const auto& [from, to] : edges) {
            appendLine(corners[from], corners[to], colorLinear);
        }
        return true;
    }

    [[nodiscard]] std::span<const DebugVertex> vertices() const noexcept
    {
        return {storage_.data(), size_};
    }

    void clear() noexcept { size_ = 0; }

private:
    static bool finite(const std::array<float, 3>& position) noexcept
    {
        return std::ranges::all_of(position, [](float value) { return std::isfinite(value); });
    }

    static bool validColor(const std::array<float, 4>& colorLinear) noexcept
    {
        return std::ranges::all_of(colorLinear, [](float value) { return value >= 0.0f && value <= 1.0f; });
    }

    void appendLine(const std::array<float, 3>& from, const std::array<float, 3>& to,
                    const std::array<float, 4>& colorLinear) noexcept
    {
        storage_[size_++] = {from, colorLinear};
        storage_[size_++] = {to, colorLinear};
    }

    std::array<DebugVertex, maxDebugVertices> storage_{};
    std::size_t size_{};
};

} // namespace kinetik::rendering
