#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace kinetik::serialization {

enum class TextureRole : std::uint8_t { baseColor, metallicRoughness, normal, emissive, occlusion };
enum class AlphaMode : std::uint8_t { opaque, mask, blend };
inline constexpr std::size_t maxMeshTextureFileBytes = 64 * 1024 * 1024;

[[nodiscard]] constexpr bool isColorTexture(TextureRole role) noexcept
{
    return role == TextureRole::baseColor || role == TextureRole::emissive;
}

struct MeshMaterial {
    std::array<float, 4> baseColor{1, 1, 1, 1};
    std::array<float, 3> emissive{};
    float metallic{1};
    float roughness{1};
    float normalScale{1};
    // Slots are indexed by TextureRole. Values index the containing texture table.
    std::array<std::optional<std::uint32_t>, 5> textures{};
    AlphaMode alphaMode{AlphaMode::opaque};
    float alphaCutoff{0.5f}; // Applies to masked materials.
    float occlusionStrength{0.0f}; // Reads R from occlusion when bound, otherwise from packed metallicRoughness.

    bool operator==(const MeshMaterial&) const = default;
};

[[nodiscard]] inline bool validMeshMaterialFactors(const MeshMaterial& material) noexcept
{
    const auto unitInterval = [](float value) { return value >= 0.0f && value <= 1.0f; };
    return std::ranges::all_of(material.baseColor, unitInterval) &&
        std::ranges::all_of(material.emissive, unitInterval) &&
        unitInterval(material.metallic) && unitInterval(material.roughness) &&
        std::isfinite(material.normalScale) &&
        (material.alphaMode == AlphaMode::opaque || material.alphaMode == AlphaMode::mask ||
         material.alphaMode == AlphaMode::blend) &&
        std::isfinite(material.alphaCutoff) && material.alphaCutoff >= 0.0f &&
        unitInterval(material.occlusionStrength);
}

[[nodiscard]] inline bool validMeshMaterialOcclusionBinding(const MeshMaterial& material) noexcept
{
    return material.occlusionStrength == 0.0f ||
        material.textures[static_cast<std::size_t>(TextureRole::occlusion)].has_value() ||
        material.textures[static_cast<std::size_t>(TextureRole::metallicRoughness)].has_value();
}

struct MeshTexture {
    TextureRole role;
    std::vector<std::byte> bytes;
};

} // namespace kinetik::serialization
