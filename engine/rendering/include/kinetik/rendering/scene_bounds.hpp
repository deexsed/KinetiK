#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace kinetik::rendering {

struct SceneSphere {
    std::array<float, 3> centre{};
    double radius{};
};

// Accumulates bounds in metres. Matrices are column-major affine transforms.
class SceneBounds {
    static constexpr auto infinity = std::numeric_limits<double>::infinity();
    std::array<double, 3> minimum{infinity, infinity, infinity};
    std::array<double, 3> maximum{-infinity, -infinity, -infinity};

public:
    void include(const std::array<float, 3>& position) noexcept
    {
        for (std::size_t axis = 0; axis < position.size(); ++axis) {
            const auto value = static_cast<double>(position[axis]);
            minimum[axis] = std::min(minimum[axis], value);
            maximum[axis] = std::max(maximum[axis], value);
        }
    }

    [[nodiscard]] bool include(const SceneBounds& local, const std::array<double, 16>& worldFromModel) noexcept
    {
        auto next = *this;
        for (std::size_t row = 0; row < 3; ++row) {
            auto low = worldFromModel[12 + row];
            auto high = low;
            for (std::size_t column = 0; column < 3; ++column) {
                const auto scale = worldFromModel[4 * column + row];
                const auto first = scale * local.minimum[column];
                const auto last = scale * local.maximum[column];
                low += std::min(first, last);
                high += std::max(first, last);
            }
            if (!(low <= high) || std::max(std::abs(low), std::abs(high)) > std::numeric_limits<float>::max()) {
                return false;
            }
            next.minimum[row] = std::min(minimum[row], low);
            next.maximum[row] = std::max(maximum[row], high);
        }
        *this = next;
        return true;
    }

    [[nodiscard]] std::optional<SceneSphere> sphere() const noexcept
    {
        if (minimum[0] > maximum[0]) return std::nullopt;
        SceneSphere result;
        std::array<double, 3> extent{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto low = minimum[axis];
            const auto high = maximum[axis];
            result.centre[axis] = static_cast<float>(std::midpoint(low, high));
            extent[axis] = std::max(high - result.centre[axis], result.centre[axis] - low);
        }
        result.radius = std::hypot(extent[0], extent[1], extent[2]);
        return result;
    }
};

} // namespace kinetik::rendering
