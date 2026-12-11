#pragma once

#include <kinetik/serialization/mesh.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace kinetik::forge {

// Imports the selected static scene of a UTF-8 glTF 2.0 document and bakes
// node transforms into the mesh. Material slots are indices into the glTF
// material array. Source and external buffers must stay under the input root.
// Callers keep the source tree stable for the duration of this synchronous
// operation. Invalid, unsupported, and unreadable input throws.
[[nodiscard]] serialization::Mesh importGltfMesh(const std::filesystem::path& root,
                                                 const std::filesystem::path& relativeSource);

struct GltfModel {
    serialization::Mesh mesh;
    std::vector<std::array<float, 4>> materialColors;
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

    // Document, then external buffers and images in their glTF table order.
    // Embedded buffer bytes are already represented by the source document.
    // Views remain valid until this snapshot is moved or destroyed.
    [[nodiscard]] std::span<const GltfSourceFile> dependencies() const noexcept;
    [[nodiscard]] serialization::Mesh compileMesh() const;
    [[nodiscard]] GltfModel compileSolid() const;

private:
    struct Source;
    explicit PreparedGltfModel(std::unique_ptr<Source> source);
    std::unique_ptr<Source> source_;

    friend PreparedGltfModel prepareGltfModel(const std::filesystem::path&, const std::filesystem::path&);
    friend serialization::Mesh importGltfMesh(const std::filesystem::path&, const std::filesystem::path&);
    friend GltfModel importSolidGltfModel(const std::filesystem::path&, const std::filesystem::path&);
};

// Reads a glTF document, external buffers and external PNG/JPEG image files
// beneath root, synchronously. Keep the source tree stable during preparation.
// Invalid or unsupported source references and I/O errors throw.
[[nodiscard]] PreparedGltfModel prepareGltfModel(const std::filesystem::path& root,
                                                 const std::filesystem::path& relativeSource);

// Imports the same scene with its opaque solid-material base colors. Material
// slots index the compact linear RGBA table. noMeshMaterial uses opaque white.
// Opaque shading ignores the imported alpha factor. Unsupported materials and
// vertex colors throw along with the geometry import errors.
[[nodiscard]] GltfModel importSolidGltfModel(const std::filesystem::path& root,
                                             const std::filesystem::path& relativeSource);

} // namespace kinetik::forge
