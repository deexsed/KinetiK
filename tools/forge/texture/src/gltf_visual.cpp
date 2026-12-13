#include <kinetik/forge/gltf_visual.hpp>

#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_texture.hpp>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

namespace kinetik::forge {

CompiledGltfModel compileGltfVisual(const PreparedGltfModel& source)
{
    auto model = source.compileVisual();
    const auto files = source.dependencies();
    CompiledGltfModel output{std::move(model.mesh), std::move(model.materials), {}};
    output.textures.reserve(model.textureSources.size());
    using serialization::TextureRole;
    constexpr auto mr = static_cast<std::size_t>(TextureRole::metallicRoughness);
    constexpr auto ao = static_cast<std::size_t>(TextureRole::occlusion);
    const auto& sources = model.textureSources;
    const auto encoded = [&](std::size_t index) -> const auto& {
        return files[sources[index].dependencyIndex].bytes;
    };
    std::vector<std::optional<std::array<unsigned, 2>>> extents(files.size());
    const auto extent = [&](std::size_t index) {
        auto& size = extents[sources[index].dependencyIndex];
        if (!size) size = gltfTextureExtent(encoded(index));
        return *size;
    };
    // Keep exactly one copy of each MR map. Prefer an authored ORM, then
    // the first compatible AO partner. Other materials can still bind independent AO.
    std::vector<std::optional<std::uint32_t>> partner(sources.size());
    for (const auto& material : output.materials) {
        const auto roughness = material.textures[mr];
        const auto occlusion = material.textures[ao];
        if (roughness && occlusion && material.occlusionStrength > 0) {
            auto& selected = partner[*roughness];
            if (sources[*roughness].dependencyIndex == sources[*occlusion].dependencyIndex ||
                (!selected && extent(*roughness) == extent(*occlusion))) {
                selected = occlusion;
            }
        }
    }
    constexpr auto maxModelTextureBytes = 256u * 1024 * 1024;
    std::size_t remaining = maxModelTextureBytes;
    std::vector<std::optional<std::uint32_t>> compiled(sources.size());
    const auto compile = [&](std::uint32_t index) {
        if (compiled[index]) return *compiled[index];
        const auto role = sources[index].role;
        auto bytes = partner[index] ? compileGltfOrm(encoded(index), encoded(*partner[index]))
                                    : compileGltfTexture(encoded(index), role);
        if (bytes.size() > remaining) {
            throw std::runtime_error{"Compiled glTF textures exceed the per-model byte budget"};
        }
        remaining -= bytes.size();
        compiled[index] = static_cast<std::uint32_t>(output.textures.size());
        output.textures.push_back({role, std::move(bytes)});
        return *compiled[index];
    };
    // Only emit separate AO maps still referenced after packing.
    for (auto& material : output.materials) {
        const auto roughness = material.textures[mr];
        if (roughness && partner[*roughness] == material.textures[ao]) {
            material.textures[ao].reset();
        }
        for (auto& index : material.textures) {
            if (index) index = compile(*index);
        }
    }
    return output;
}

} // namespace kinetik::forge
