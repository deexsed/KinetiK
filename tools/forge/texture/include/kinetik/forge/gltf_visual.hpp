#pragma once

#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/mesh_material.hpp>

#include <cstddef>
#include <list>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::forge {

class PreparedGltfModel;

struct CompiledGltfModel {
    serialization::Mesh mesh;
    std::vector<serialization::MeshMaterial> materials;
    std::vector<serialization::MeshTexture> textures;
};

// One owner per map compilation or Studio model worker. Access serially.
// The LRU owns both the exact encoded source files and their KTX2 output.
// Its byte limit covers both, including any separate AO input.
class GltfTextureCache final {
public:
    explicit GltfTextureCache(std::size_t entryLimit = 64, std::size_t byteLimit = 64 * 1024 * 1024)
        : entryLimit_{entryLimit}, byteLimit_{byteLimit} {}
    GltfTextureCache(const GltfTextureCache&) = delete;
    GltfTextureCache& operator=(const GltfTextureCache&) = delete;

    // Inputs are borrowed for the call. The caller owns the returned KTX2.
    // Failed encodes throw without publishing or evicting entries.
    [[nodiscard]] std::vector<std::byte> compile(std::span<const std::byte> source, serialization::TextureRole role,
        std::optional<std::span<const std::byte>> occlusion = std::nullopt);
    [[nodiscard]] std::size_t encodes() const noexcept { return encodes_; }
    [[nodiscard]] std::size_t hits() const noexcept { return hits_; }

private:
    struct Entry {
        serialization::TextureRole role;
        std::vector<std::byte> source;
        std::vector<std::byte> occlusion;
        std::vector<std::byte> encoded;

        [[nodiscard]] std::size_t bytes() const noexcept
        {
            return source.capacity() + occlusion.capacity() + encoded.capacity();
        }
    };
    const std::size_t entryLimit_;
    const std::size_t byteLimit_;
    std::list<Entry> entries_;
    std::size_t retainedBytes_{};
    std::size_t encodes_{};
    std::size_t hits_{};
};

// The snapshot and cache are borrowed throughout synchronous compilation. All returned
// resources own their data and can be transferred to the render thread.
[[nodiscard]] CompiledGltfModel compileGltfVisual(const PreparedGltfModel& source, GltfTextureCache& textures);

} // namespace kinetik::forge
