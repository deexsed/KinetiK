#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace kinetik::rendering {

enum class Quality { low, medium, high, ultra };

struct QualitySettings {
    float fullDetailPixels;
    std::uint32_t particleLimit;
    std::uint32_t decalLimit;
    std::uint32_t shadowResolution;
    float shadowRadiusMetres;
    std::uint32_t maxTextureEdge;
    std::uint32_t debrisLimit;
};

[[nodiscard]] constexpr QualitySettings qualitySettings(Quality quality)
{
    switch (quality) {
    case Quality::low: return {240, 512, 32, 1024, 40, 1024, 32};
    case Quality::medium: return {160, 1024, 64, 2048, 64, 2048, 64};
    case Quality::high: return {96, 2048, 128, 2048, 80, 4096, 128};
    case Quality::ultra: return {48, 4096, 256, 4096, 120, std::numeric_limits<std::uint32_t>::max(), 256};
    }
    throw std::invalid_argument{"Invalid quality profile"};
}

// Two triangles per trail, twelve per decal, at most three visible quads per fragment.
inline constexpr std::size_t maxEffectVertices =
    6 * qualitySettings(Quality::ultra).particleLimit + 36 * qualitySettings(Quality::ultra).decalLimit +
    18 * qualitySettings(Quality::ultra).debrisLimit;

[[nodiscard]] constexpr Quality parseQuality(std::string_view name)
{
    if (name == "low") return Quality::low;
    if (name == "medium") return Quality::medium;
    if (name == "high") return Quality::high;
    if (name == "ultra") return Quality::ultra;
    throw std::invalid_argument{"Expected --quality low, medium, high or ultra"};
}

// Project all corners of a model-space box. Near-plane intersections retain full detail.
// The maximum extent is measured in framebuffer pixels, independent of view aspect ratio.
[[nodiscard]] inline float projectedPixels(const std::array<float, 3>& minimum, const std::array<float, 3>& maximum,
                                       const std::array<float, 16>& clip, float width, float height) noexcept
{
    float left = 0, right = 0, bottom = 0, top = 0;
    for (unsigned corner = 0; corner < 8; ++corner) {
        const float x = (corner & 1) ? maximum[0] : minimum[0];
        const float y = (corner & 2) ? maximum[1] : minimum[1];
        const float z = (corner & 4) ? maximum[2] : minimum[2];
        const auto component = [&](int i) {
            return x * clip[i] + y * clip[4 + i] + z * clip[8 + i] + clip[12 + i];
        };
        const float w = component(3);
        if (!(w > 0 && component(2) > 0)) return std::numeric_limits<float>::max();
        const float u = component(0) / w;
        const float v = component(1) / w;
        left = corner ? std::min(left, u) : u;
        right = corner ? std::max(right, u) : u;
        bottom = corner ? std::min(bottom, v) : v;
        top = corner ? std::max(top, v) : v;
    }
    return 0.5f * std::max((right - left) * width, (top - bottom) * height);
}

[[nodiscard]] inline unsigned meshDetail(const std::array<float, 3>& minimum, const std::array<float, 3>& maximum,
                                         const std::array<float, 16>& clip, float width, float height,
                                         QualitySettings settings) noexcept
{
    const float pixels = projectedPixels(minimum, maximum, clip, width, height);
    if (pixels >= settings.fullDetailPixels) return 0;
    return pixels >= settings.fullDetailPixels * 0.4f ? 1 : 2;
}

} // namespace kinetik::rendering
