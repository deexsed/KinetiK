#include "visual_cache.hpp"

#include <kinetik/serialization/map_package.hpp>
#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace kinetik::forge {
namespace {

using namespace serialization;

constexpr std::string_view metadataName = "materials.meta";
constexpr std::string_view meshName = "mesh.kmesh";
constexpr std::array metadataMagic{std::byte{'K'}, std::byte{'V'}, std::byte{'M'}, std::byte{'3'}};
constexpr std::array meshMagic{std::byte{'K'}, std::byte{'M'}, std::byte{'S'}, std::byte{'H'}};
constexpr std::array ktx2Magic{std::byte{0xab}, std::byte{'K'}, std::byte{'T'}, std::byte{'X'},
                               std::byte{' '}, std::byte{'2'}, std::byte{'0'}, std::byte{0xbb},
                               std::byte{0x0d}, std::byte{0x0a}, std::byte{0x1a}, std::byte{0x0a}};
constexpr std::size_t fieldBytes = sizeof(std::uint32_t);
constexpr std::size_t headerBytes = metadataMagic.size() + 2 * fieldBytes;
constexpr std::size_t minMeshBytes = 20;
constexpr std::size_t minKtx2Bytes = 80;
constexpr auto missingTexture = std::numeric_limits<std::uint32_t>::max();
constexpr std::array roles{TextureRole::baseColor, TextureRole::metallicRoughness, TextureRole::normal,
                           TextureRole::emissive, TextureRole::occlusion};
constexpr std::size_t materialBytes = (4 + 3 + 3 + roles.size() + 2) * fieldBytes + sizeof(std::uint8_t);
static_assert(roles.size() == std::tuple_size_v<decltype(MeshMaterial::textures)>);
static_assert(sizeof(float) == fieldBytes && std::numeric_limits<float>::is_iec559);
static_assert(std::endian::native == std::endian::little || std::endian::native == std::endian::big);
static_assert(maxMapTextures < missingTexture);

std::uint32_t littleEndian(std::uint32_t value)
{
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(value);
    }
    return value;
}

void appendField(std::vector<std::byte>& output, std::uint32_t value)
{
    const auto bytes = std::bit_cast<std::array<std::byte, fieldBytes>>(littleEndian(value));
    output.insert(output.end(), bytes.begin(), bytes.end());
}

std::uint32_t takeField(std::span<const std::byte>& input)
{
    std::uint32_t value{};
    std::memcpy(&value, input.data(), fieldBytes);
    input = input.subspan(fieldBytes);
    return littleEndian(value);
}

void appendFloat(std::vector<std::byte>& output, float value)
{
    appendField(output, value == 0.0f ? 0u : std::bit_cast<std::uint32_t>(value));
}

std::string textureName(std::size_t index)
{
    return std::format("texture-{:08d}.ktx2", index);
}

bool validMeshArtifact(std::span<const std::byte> bytes)
{
    if (bytes.size() < minMeshBytes || bytes.size() > maxMeshFileBytes ||
        !std::ranges::equal(bytes.first(meshMagic.size()), meshMagic)) {
        return false;
    }
    bytes = bytes.subspan(meshMagic.size());
    return takeField(bytes) == meshVersion;
}

bool validTextureArtifact(std::span<const std::byte> bytes)
{
    return bytes.size() >= minKtx2Bytes && bytes.size() <= maxMeshTextureFileBytes &&
        std::ranges::equal(bytes.first(ktx2Magic.size()), ktx2Magic);
}

bool validMaterials(std::span<const MeshMaterial> materials, std::span<const MeshTexture> textures)
{
    std::vector<bool> used(textures.size());
    for (const auto& material : materials) {
        if (!validMeshMaterialFactors(material) || !validMeshMaterialOcclusionBinding(material)) {
            return false;
        }
        for (const auto role : roles) {
            if (const auto binding = material.textures[static_cast<std::size_t>(role)]) {
                if (*binding >= textures.size() || textures[*binding].role != role) {
                    return false;
                }
                used[*binding] = true;
            }
        }
    }
    return std::ranges::all_of(used, [](bool referenced) { return referenced; });
}

void writeMaterial(std::vector<std::byte>& output, const MeshMaterial& material)
{
    for (const auto component : material.baseColor) {
        appendFloat(output, component);
    }
    for (const auto component : material.emissive) {
        appendFloat(output, component);
    }
    appendFloat(output, material.metallic);
    appendFloat(output, material.roughness);
    appendFloat(output, material.normalScale);
    for (const auto binding : material.textures) {
        appendField(output, binding.value_or(missingTexture));
    }
    output.push_back(static_cast<std::byte>(material.alphaMode));
    appendFloat(output, material.alphaCutoff);
    appendFloat(output, material.occlusionStrength);
}

MeshMaterial readMaterial(std::span<const std::byte>& input)
{
    const auto readFloat = [&input] { return std::bit_cast<float>(takeField(input)); };
    MeshMaterial material;
    std::ranges::generate(material.baseColor, readFloat);
    std::ranges::generate(material.emissive, readFloat);
    material.metallic = readFloat();
    material.roughness = readFloat();
    material.normalScale = readFloat();
    for (auto& binding : material.textures) {
        if (const auto index = takeField(input); index != missingTexture) {
            binding = index;
        }
    }
    material.alphaMode = static_cast<AlphaMode>(std::to_integer<std::uint8_t>(input.front()));
    input = input.subspan(sizeof(std::uint8_t));
    material.alphaCutoff = readFloat();
    material.occlusionStrength = readFloat();
    return material;
}

} // namespace

std::vector<CacheArtifact> encodeCachedVisual(std::span<const std::byte> meshBytes,
                                              std::span<const MeshMaterial> materials,
                                              std::span<const MeshTexture> textures)
{
    if (materials.size() > maxMeshPrimitives || textures.size() > maxMapTextures ||
        !validMeshArtifact(meshBytes) || !validMaterials(materials, textures) ||
        !std::ranges::all_of(textures, [](const MeshTexture& texture) { return validTextureArtifact(texture.bytes); })) {
        throw std::invalid_argument{"Invalid Forge visual cache payload"};
    }
    std::vector<std::byte> metadata;
    metadata.reserve(headerBytes + materials.size() * materialBytes + textures.size() * fieldBytes);
    metadata.insert(metadata.end(), metadataMagic.begin(), metadataMagic.end());
    appendField(metadata, static_cast<std::uint32_t>(materials.size()));
    appendField(metadata, static_cast<std::uint32_t>(textures.size()));
    for (const auto& material : materials) {
        writeMaterial(metadata, material);
    }
    for (const auto& texture : textures) {
        appendField(metadata, static_cast<std::uint32_t>(texture.role));
    }

    std::vector<CacheArtifact> artifacts;
    artifacts.reserve(2 + textures.size());
    artifacts.push_back({std::string{metadataName}, std::move(metadata)});
    artifacts.push_back({std::string{meshName}, {meshBytes.begin(), meshBytes.end()}});
    for (std::size_t i = 0; i < textures.size(); ++i) {
        artifacts.push_back({textureName(i), textures[i].bytes});
    }
    return artifacts;
}

std::optional<CachedVisual> decodeCachedVisual(std::vector<CacheArtifact> artifacts)
{
    if (artifacts.size() < 2 || artifacts[0].name != metadataName || artifacts[1].name != meshName ||
        !validMeshArtifact(artifacts[1].bytes)) {
        return std::nullopt;
    }
    std::span<const std::byte> metadata = artifacts[0].bytes;
    if (metadata.size() < headerBytes || !std::ranges::equal(metadata.first(metadataMagic.size()), metadataMagic)) {
        return std::nullopt;
    }
    metadata = metadata.subspan(metadataMagic.size());
    const auto materialCount = takeField(metadata);
    const auto textureCount = takeField(metadata);
    if (materialCount > maxMeshPrimitives || textureCount > maxMapTextures || artifacts.size() != 2 + textureCount ||
        metadata.size() != materialCount * materialBytes + textureCount * fieldBytes) {
        return std::nullopt;
    }

    CachedVisual decoded;
    decoded.materials.reserve(materialCount);
    for (std::uint32_t i = 0; i < materialCount; ++i) {
        decoded.materials.push_back(readMaterial(metadata));
    }
    decoded.textures.reserve(textureCount);
    for (std::uint32_t i = 0; i < textureCount; ++i) {
        const auto role = takeField(metadata);
        auto& artifact = artifacts[2 + i];
        if (role >= roles.size() || artifact.name != textureName(i) || !validTextureArtifact(artifact.bytes)) {
            return std::nullopt;
        }
        decoded.textures.push_back({static_cast<TextureRole>(role), std::move(artifact.bytes)});
    }
    if (!validMaterials(decoded.materials, decoded.textures)) {
        return std::nullopt;
    }
    decoded.mesh = std::move(artifacts[1].bytes);
    return decoded;
}

} // namespace kinetik::forge
