#pragma once

#include <kinetik/serialization/mesh.hpp>

#include <array>
#include <filesystem>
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

// Imports the same scene with its opaque solid-material base colors. Material
// slots index the compact linear RGBA table. noMeshMaterial uses opaque white.
// Opaque shading ignores the imported alpha factor. Unsupported materials and
// vertex colors throw along with the geometry import errors.
[[nodiscard]] GltfModel importSolidGltfModel(const std::filesystem::path& root,
                                             const std::filesystem::path& relativeSource);

} // namespace kinetik::forge
