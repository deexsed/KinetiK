#pragma once

#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/mesh_material.hpp>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace kinetik::forge {

// Imports the selected static scene of a glTF 2.0 JSON or GLB document and bakes
// node transforms into the mesh. Material slots are indices into the glTF
// material array. Source and external buffers must stay under the input root.
// Callers keep the source tree stable for the duration of this synchronous
// operation. Invalid, unsupported, and unreadable input throws.
[[nodiscard]] serialization::Mesh importGltfMesh(const std::filesystem::path& root,
                                                 const std::filesystem::path& relativeSource);

struct GltfTextureSource {
    std::size_t dependencyIndex;
    serialization::TextureRole role;
    bool operator==(const GltfTextureSource&) const = default;
};

struct GltfModel {
    serialization::Mesh mesh;
    std::vector<serialization::MeshMaterial> materials;
    std::vector<GltfTextureSource> textureSources;
};

enum class GltfSourceKind { document, buffer, image };

struct GltfSourceFile {
    GltfSourceKind kind;
    std::filesystem::path relativePath;
    std::vector<std::byte> bytes;
};

// Owns the source data consumed by the compiler. Preparation reads each
// dependency without building vertices or compacting materials.
class PreparedGltfModel final {
public:
    ~PreparedGltfModel();
    PreparedGltfModel(PreparedGltfModel&&) noexcept;
    PreparedGltfModel& operator=(PreparedGltfModel&&) noexcept;

    // Entire document, then external buffers, then all images in glTF table order.
    // Embedded buffers belong to the document. Embedded images use the document path.
    // Views remain valid until this snapshot is moved or destroyed.
    [[nodiscard]] std::span<const GltfSourceFile> dependencies() const noexcept;
    [[nodiscard]] serialization::Mesh compileMesh() const;
    // Metallic-roughness materials, UV0 and authored tangent frames.
    // Mesh slots address materials. Material texture slots address textureSources,
    // whose dependency indexes refer to this snapshot's exact owned image bytes.
    // A primitive with no material uses the default glTF material.
    [[nodiscard]] GltfModel compileVisual() const;

private:
    struct Source;
    explicit PreparedGltfModel(std::unique_ptr<Source> source);
    std::unique_ptr<Source> source_;

    friend PreparedGltfModel prepareGltfModel(const std::filesystem::path&, const std::filesystem::path&);
    friend serialization::Mesh importGltfMesh(const std::filesystem::path&, const std::filesystem::path&);
};

// Reads a glTF or GLB, its buffers and embedded or external PNG/JPEG images
// beneath root, synchronously. Keep the source tree stable during preparation.
// Invalid or unsupported source references and I/O errors throw.
[[nodiscard]] PreparedGltfModel prepareGltfModel(const std::filesystem::path& root,
                                                 const std::filesystem::path& relativeSource);

} // namespace kinetik::forge
