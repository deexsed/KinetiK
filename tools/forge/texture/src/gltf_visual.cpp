#include <kinetik/forge/gltf_visual.hpp>

#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_texture.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

namespace kinetik::forge {

std::vector<std::byte> GltfTextureCache::compile(std::span<const std::byte> source, serialization::TextureRole role,
                                                 std::optional<std::span<const std::byte>> occlusion)
{
    if (occlusion && (occlusion->empty() || role != serialization::TextureRole::metallicRoughness)) {
        throw std::runtime_error{"ORM packing requires metallic/roughness and a non-empty occlusion source"};
    }
    const auto ao = occlusion.value_or(std::span<const std::byte>{});
    const auto hit = std::ranges::find_if(entries_, [&](const Entry& entry) {
        return entry.role == role && std::ranges::equal(entry.source, source) && std::ranges::equal(entry.occlusion, ao);
    });
    if (hit != entries_.end()) {
        entries_.splice(entries_.begin(), entries_, hit);
        ++hits_;
        return hit->encoded;
    }

    auto encoded = occlusion ? compileGltfOrm(source, ao) : compileGltfTexture(source, role);
    ++encodes_;
    // The compiler has bounded all three sizes. Oversized results still
    // belong to the caller but must not displace reusable entries.
    if (entryLimit_ && source.size() + ao.size() + encoded.size() <= byteLimit_) {
        Entry entry{role, {source.begin(), source.end()}, {ao.begin(), ao.end()}, encoded};
        const auto bytes = entry.bytes();
        if (bytes <= byteLimit_) {
            entries_.push_front(std::move(entry));
            retainedBytes_ += bytes;
            while (entries_.size() > entryLimit_ || retainedBytes_ > byteLimit_) {
                retainedBytes_ -= entries_.back().bytes();
                entries_.pop_back();
            }
        }
    }
    return encoded;
}

CompiledGltfModel compileGltfVisual(const PreparedGltfModel& source, GltfTextureCache& textures)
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
        std::optional<std::span<const std::byte>> occlusion;
        if (partner[index]) occlusion = encoded(*partner[index]);
        auto bytes = textures.compile(encoded(index), role, occlusion);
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
