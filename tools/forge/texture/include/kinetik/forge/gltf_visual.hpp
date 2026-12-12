#pragma once

#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/mesh_material.hpp>

#include <vector>

namespace kinetik::forge {

class PreparedGltfModel;

struct CompiledGltfModel {
    serialization::Mesh mesh;
    std::vector<serialization::MeshMaterial> materials;
    std::vector<serialization::MeshTexture> textures;
};

// The snapshot is borrowed throughout synchronous compilation. All returned
// resources own their data and can be transferred to the render thread.
[[nodiscard]] CompiledGltfModel compileGltfVisual(const PreparedGltfModel& source);

} // namespace kinetik::forge
