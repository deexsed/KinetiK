#include <kinetik/forge/gltf_visual.hpp>

#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_texture.hpp>

#include <stdexcept>
#include <utility>

namespace kinetik::forge {

CompiledGltfModel compileGltfVisual(const PreparedGltfModel& source)
{
    auto model = source.compileVisual();
    const auto files = source.dependencies();
    CompiledGltfModel output{std::move(model.mesh), std::move(model.materials), {}};
    output.textures.reserve(model.textureSources.size());
    constexpr auto maxModelTextureBytes = 256u * 1024 * 1024;
    std::size_t remaining = maxModelTextureBytes;
    for (const auto& texture : model.textureSources) {
        auto bytes = compileGltfTexture(files[texture.dependencyIndex].bytes, texture.role);
        if (bytes.size() > remaining) {
            throw std::runtime_error{"Compiled glTF textures exceed the per-model byte budget"};
        }
        remaining -= bytes.size();
        output.textures.push_back({texture.role, std::move(bytes)});
    }
    return output;
}

} // namespace kinetik::forge
