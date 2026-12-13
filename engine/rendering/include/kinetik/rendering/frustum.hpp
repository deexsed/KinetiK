#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace kinetik::rendering {

// Finite model-space bounds. clipFromModel is column-major, Vulkan depth is [0, w].
struct MeshBounds {
    std::array<float, 3> minimum;
    std::array<float, 3> maximum;

    void include(const std::array<float, 3>& position) noexcept
    {
        for (int i = 0; i < 3; ++i) {
            minimum[i] = std::min(minimum[i], position[i]);
            maximum[i] = std::max(maximum[i], position[i]);
        }
    }

    [[nodiscard]] bool outsideFrustum(const std::array<float, 16>& clipFromModel) const noexcept
    {
        // Maximize each inward-facing plane equation over the box. Include the
        // rounding error of the shader's two dot products before cancellation.
        for (int plane = 0; plane < 6; ++plane) {
            const int row = plane / 2;
            double support = 0;
            double magnitude = 0;
            for (int column = 0; column < 4; ++column) {
                const double axis = clipFromModel[column * 4 + row];
                const double w = plane == 4 ? 0.0 : clipFromModel[column * 4 + 3];
                const double coefficient = plane % 2 == 0 ? w + axis : w - axis;
                const double corner = column == 3 ? 1.0 : coefficient >= 0 ? maximum[column] : minimum[column];
                support += coefficient * corner;
                const double extent = column == 3 ? 1.0 : std::max(std::abs(minimum[column]), std::abs(maximum[column]));
                magnitude += (std::abs(w) + std::abs(axis)) * extent;
            }
            if (support < -8 * std::numeric_limits<float>::epsilon() * magnitude) {
                return true;
            }
        }
        return false;
    }
};

} // namespace kinetik::rendering
