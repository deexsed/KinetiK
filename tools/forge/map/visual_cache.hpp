#pragma once

#include "content_cache.hpp"

#include <kinetik/serialization/mesh_material.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::forge {

struct CachedVisual {
    std::vector<std::byte> mesh;
    std::vector<serialization::MeshMaterial> materials;
    std::vector<serialization::MeshTexture> textures;
};

// Encodes an ordered Forge output set for ContentCache. Material texture
// indices address the supplied texture span. Invalid input throws.
[[nodiscard]] std::vector<CacheArtifact> encodeCachedVisual(
    std::span<const std::byte> meshBytes, std::span<const serialization::MeshMaterial> materials,
    std::span<const serialization::MeshTexture> textures);

// Consumes the verified entry from ContentCache and moves out compiled blobs.
// An unexpected schema, artifact layout or invalid field is a cache miss.
[[nodiscard]] std::optional<CachedVisual> decodeCachedVisual(std::vector<CacheArtifact> artifacts);

} // namespace kinetik::forge
