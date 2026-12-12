#include <kinetik/serialization/map_package.hpp>

#include <kinetik/core/file.hpp>

#include "map_package_generated.h"

#include <blake3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kinetik::serialization {
namespace {

constexpr std::uint16_t packageVersion = 3;
constexpr std::size_t minPackageBytes = 16;
constexpr std::size_t maxPackageMaterials = 131'072;
constexpr auto noTexture = std::numeric_limits<std::uint32_t>::max();
constexpr std::array textureRoles{TextureRole::baseColor, TextureRole::metallicRoughness,
                                  TextureRole::normal, TextureRole::emissive};
static_assert(BLAKE3_OUT_LEN == Revision{}.size());
static_assert(std::tuple_size_v<decltype(MeshMaterial::textures)> == textureRoles.size());
static_assert(maxMapTextures < noTexture);

template<class T>
bool canonicalIds(const auto& records, T projection)
{
    return std::ranges::is_sorted(records, {}, projection) &&
        std::ranges::adjacent_find(records, {}, projection) == records.end() &&
        std::ranges::none_of(records, [](const core::Uuid& id) { return id == core::Uuid{}; }, projection);
}

void validatePackage(const MapPackage& package)
{
    if (package.mapId == core::Uuid{} || package.entityIds.size() > maxMapEntities ||
        !canonicalIds(package.entityIds, std::identity{})) {
        throw std::runtime_error{"Invalid map or entity UUID table"};
    }
    if (package.collisionRevision == Revision{}) {
        throw std::runtime_error{"Map collision revision must be nonzero"};
    }
    if (package.target == MapTarget::server) {
        if (!package.meshes.empty() || !package.instances.empty() || !package.textures.empty()) {
            throw std::runtime_error{"Invalid server map package contents"};
        }
        return;
    }
    if (package.target != MapTarget::client ||
        package.meshes.size() > maxMapEntities || package.instances.size() > maxMapEntities ||
        package.textures.size() > maxMapTextures ||
        !canonicalIds(package.meshes, &MapMesh::assetId) ||
        !canonicalIds(package.instances, &MapInstance::entityId)) {
        throw std::runtime_error{"Invalid client map package contents"};
    }

    if (!std::ranges::is_sorted(package.textures) ||
        std::ranges::adjacent_find(package.textures) != package.textures.end() ||
        std::ranges::any_of(package.textures, [](const MapTexture& texture) {
            return texture.contentHash == Revision{} || !std::ranges::contains(textureRoles, texture.role);
        })) {
        throw std::runtime_error{"Invalid map texture table"};
    }
    std::vector<bool> usedTextures(package.textures.size());
    std::size_t materialCount = 0;
    for (const auto& mesh : package.meshes) {
        if (mesh.contentHash == Revision{} || mesh.materials.size() > maxPackageMaterials - materialCount) {
            throw std::runtime_error{"Invalid map mesh resource hash or material count"};
        }
        materialCount += mesh.materials.size();
        for (const auto& material : mesh.materials) {
            if (!validMeshMaterialFactors(material)) {
                throw std::runtime_error{"Invalid map mesh material factors"};
            }
            for (const auto role : textureRoles) {
                if (const auto texture = material.textures[static_cast<std::size_t>(role)]) {
                    if (*texture >= package.textures.size() || package.textures[*texture].role != role) {
                        throw std::runtime_error{"Invalid map mesh material texture reference or role"};
                    }
                    usedTextures[*texture] = true;
                }
            }
        }
    }
    if (!std::ranges::all_of(usedTextures, std::identity{})) {
        throw std::runtime_error{"Map package contains an unreferenced texture"};
    }

    std::vector<bool> usedMeshes(package.meshes.size());
    for (const auto& instance : package.instances) {
        if (!std::ranges::binary_search(package.entityIds, instance.entityId)) {
            throw std::runtime_error{"Map instance references an unknown entity UUID"};
        }
        const auto mesh = std::ranges::lower_bound(package.meshes, instance.assetId, {}, &MapMesh::assetId);
        if (mesh == package.meshes.end() || mesh->assetId != instance.assetId) {
            throw std::runtime_error{"Map instance references an unknown mesh UUID"};
        }
        usedMeshes[static_cast<std::size_t>(mesh - package.meshes.begin())] = true;
        const auto& transform = instance.worldFromModel;
        if (transform[3] != 0.0 || transform[7] != 0.0 || transform[11] != 0.0 || transform[15] != 1.0 ||
            !std::ranges::all_of(transform, [](double value) {
                return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
            })) {
            throw std::runtime_error{"Invalid map instance affine matrix"};
        }
    }
    if (!std::ranges::all_of(usedMeshes, std::identity{})) {
        throw std::runtime_error{"Map package contains an unreferenced mesh"};
    }
}

template<std::size_t Size>
flatbuffers::span<const std::uint8_t, Size> wireBytes(const std::array<std::byte, Size>& bytes)
{
    return flatbuffers::span<const std::uint8_t, Size>{
        reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

template<std::uint16_t Size>
std::array<std::byte, Size> readBytes(const flatbuffers::Array<std::uint8_t, Size>& bytes)
{
    std::array<std::byte, Size> result{};
    std::ranges::transform(bytes, result.begin(), [](std::uint8_t value) { return std::byte{value}; });
    return result;
}

template<class T>
T canonicalNumber(T value)
{
    return value == T{} ? T{} : value;
}

mapfb::TextureRole wireRole(TextureRole role)
{
    switch (role) {
    case TextureRole::baseColor: return mapfb::TextureRole::BaseColor;
    case TextureRole::metallicRoughness: return mapfb::TextureRole::MetallicRoughness;
    case TextureRole::normal: return mapfb::TextureRole::Normal;
    case TextureRole::emissive: return mapfb::TextureRole::Emissive;
    }
    throw std::runtime_error{"Unknown map texture role"};
}

TextureRole readRole(mapfb::TextureRole role)
{
    switch (role) {
    case mapfb::TextureRole::BaseColor: return TextureRole::baseColor;
    case mapfb::TextureRole::MetallicRoughness: return TextureRole::metallicRoughness;
    case mapfb::TextureRole::Normal: return TextureRole::normal;
    case mapfb::TextureRole::Emissive: return TextureRole::emissive;
    default: throw std::runtime_error{"Unknown map texture role"};
    }
}

mapfb::Material wireMaterial(const MeshMaterial& material)
{
    auto baseColor = material.baseColor;
    auto emissive = material.emissive;
    std::ranges::transform(baseColor, baseColor.begin(), canonicalNumber<float>);
    std::ranges::transform(emissive, emissive.begin(), canonicalNumber<float>);
    std::array<std::uint32_t, 4> textures{};
    std::ranges::transform(material.textures, textures.begin(), [](const auto& value) { return value.value_or(noTexture); });
    return mapfb::Material{flatbuffers::span<const float, 4>{baseColor.data(), baseColor.size()},
                           flatbuffers::span<const float, 3>{emissive.data(), emissive.size()},
                           canonicalNumber(material.metallic), canonicalNumber(material.roughness),
                           canonicalNumber(material.normalScale),
                           flatbuffers::span<const std::uint32_t, 4>{textures.data(), textures.size()}};
}

MeshMaterial readMaterial(const mapfb::Material& material)
{
    MeshMaterial decoded;
    std::ranges::copy(*material.base_color(), decoded.baseColor.begin());
    std::ranges::copy(*material.emissive(), decoded.emissive.begin());
    decoded.metallic = material.metallic();
    decoded.roughness = material.roughness();
    decoded.normalScale = material.normal_scale();
    for (std::uint16_t i = 0; i < decoded.textures.size(); ++i) {
        if (const auto index = material.texture_indices()->Get(i); index != noTexture) {
            decoded.textures[i] = index;
        }
    }
    return decoded;
}

std::vector<std::byte> writePackage(const MapPackage& package, const Revision& revision)
{
    flatbuffers::FlatBufferBuilder builder;
    std::vector<mapfb::Uuid> entityIds;
    entityIds.reserve(package.entityIds.size());
    for (const auto& id : package.entityIds) {
        entityIds.emplace_back(wireBytes(id));
    }
    std::vector<flatbuffers::Offset<mapfb::Mesh>> meshes;
    meshes.reserve(package.meshes.size());
    for (const auto& mesh : package.meshes) {
        std::vector<mapfb::Material> materials;
        materials.reserve(mesh.materials.size());
        std::ranges::transform(mesh.materials, std::back_inserter(materials), wireMaterial);
        const mapfb::Uuid assetId{wireBytes(mesh.assetId)};
        const mapfb::Digest contentHash{wireBytes(mesh.contentHash)};
        meshes.push_back(mapfb::CreateMesh(builder, &assetId, &contentHash, builder.CreateVectorOfStructs(materials)));
    }
    std::vector<mapfb::Instance> instances;
    instances.reserve(package.instances.size());
    for (const auto& instance : package.instances) {
        std::array<double, 16> transform{};
        std::ranges::transform(instance.worldFromModel, transform.begin(), canonicalNumber<double>);
        instances.emplace_back(mapfb::Uuid{wireBytes(instance.entityId)}, mapfb::Uuid{wireBytes(instance.assetId)},
                               flatbuffers::span<const double, 16>{transform.data(), transform.size()});
    }
    std::vector<mapfb::Texture> textures;
    textures.reserve(package.textures.size());
    for (const auto& texture : package.textures) {
        textures.emplace_back(mapfb::Digest{wireBytes(texture.contentHash)}, wireRole(texture.role));
    }
    const mapfb::Uuid mapId{wireBytes(package.mapId)};
    const mapfb::Digest mapRevision{wireBytes(revision)};
    const mapfb::Digest checksum{};
    const mapfb::Digest collisionRevision{wireBytes(package.collisionRevision)};
    const auto target = package.target == MapTarget::server ? mapfb::Target::Server : mapfb::Target::Client;
    const auto wireEntities = builder.CreateVectorOfStructs(entityIds);
    const auto wireMeshes = builder.CreateVector(meshes);
    const auto wireInstances = builder.CreateVectorOfStructs(instances);
    const auto wireTextures = builder.CreateVectorOfStructs(textures);
    const auto root = mapfb::CreateMapPackage(builder, packageVersion, target, &mapId, &mapRevision, &checksum,
                                              wireEntities, &collisionRevision,
                                              wireMeshes, wireInstances, wireTextures);
    mapfb::FinishSizePrefixedMapPackageBuffer(builder, root);
    if (builder.GetSize() > maxMapPackageBytes) {
        throw std::runtime_error{"Compiled map package exceeds its size limit"};
    }
    const auto* bytes = reinterpret_cast<const std::byte*>(builder.GetBufferPointer());
    return {bytes, bytes + builder.GetSize()};
}

Revision finishHash(const blake3_hasher& hasher) noexcept
{
    Revision hash{};
    blake3_hasher_finalize(&hasher, reinterpret_cast<std::uint8_t*>(hash.data()), hash.size());
    return hash;
}

std::size_t checksumOffset(const mapfb::MapPackage& data, std::span<const std::byte> packet)
{
    // Called after FlatBuffers validation or on a buffer we just encoded.
    const auto* checksum = reinterpret_cast<const std::byte*>(data.checksum()->bytes()->Data());
    return static_cast<std::size_t>(checksum - packet.data());
}

Revision manifestChecksum(std::span<const std::byte> packet, std::size_t offset) noexcept
{
    constexpr Revision zero{};
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, packet.data(), offset);
    blake3_hasher_update(&hasher, zero.data(), zero.size());
    const auto suffix = packet.subspan(offset + zero.size());
    blake3_hasher_update(&hasher, suffix.data(), suffix.size());
    return finishHash(hasher);
}

MapPackage readPackage(const mapfb::MapPackage& source)
{
    MapPackage result{};
    switch (source.target()) {
    case mapfb::Target::Client: result.target = MapTarget::client; break;
    case mapfb::Target::Server: result.target = MapTarget::server; break;
    default: throw std::runtime_error{"Unknown map package target"};
    }
    result.mapId = readBytes(*source.map_id()->bytes());
    result.revision = readBytes(*source.revision()->bytes());
    if (result.revision == Revision{}) {
        throw std::runtime_error{"Map package revision must be nonzero"};
    }
    result.collisionRevision = readBytes(*source.collision_revision()->bytes());
    const auto& entityIds = *source.entity_ids();
    const auto& meshes = *source.meshes();
    const auto& instances = *source.instances();
    const auto& textures = *source.textures();
    if (entityIds.size() > maxMapEntities || meshes.size() > maxMapEntities || instances.size() > maxMapEntities ||
        textures.size() > maxMapTextures) {
        throw std::runtime_error{"Map package record count exceeds its limit"};
    }
    result.entityIds.reserve(entityIds.size());
    for (const auto* id : entityIds) {
        result.entityIds.push_back(readBytes(*id->bytes()));
    }
    std::size_t materialCount = 0;
    result.meshes.reserve(meshes.size());
    for (const auto* mesh : meshes) {
        const auto& materials = *mesh->materials();
        if (materials.size() > maxPackageMaterials - materialCount) {
            throw std::runtime_error{"Map package material count exceeds its limit"};
        }
        materialCount += materials.size();
        MapMesh decoded{readBytes(*mesh->asset_id()->bytes()), readBytes(*mesh->content_hash()->bytes()), {}};
        decoded.materials.reserve(materials.size());
        for (const auto* material : materials) {
            decoded.materials.push_back(readMaterial(*material));
        }
        result.meshes.push_back(std::move(decoded));
    }
    result.instances.reserve(instances.size());
    for (const auto* instance : instances) {
        MapInstance decoded{readBytes(*instance->entity_id().bytes()), readBytes(*instance->asset_id().bytes()), {}};
        std::ranges::copy(*instance->world_from_model(), decoded.worldFromModel.begin());
        result.instances.push_back(decoded);
    }
    result.textures.reserve(textures.size());
    for (const auto* texture : textures) {
        result.textures.push_back({readBytes(*texture->content_hash().bytes()), readRole(texture->role())});
    }
    validatePackage(result);
    return result;
}

} // namespace

Revision mapContentHash(std::span<const std::byte> bytes) noexcept
{
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, bytes.data(), bytes.size());
    return finishHash(hasher);
}

Revision computeMapRevision(const MapPackage& client, const MapPackage& server)
{
    if (client.target != MapTarget::client || server.target != MapTarget::server ||
        client.mapId != server.mapId || client.entityIds != server.entityIds ||
        client.collisionRevision != server.collisionRevision) {
        throw std::runtime_error{"Client and server metadata must describe the same map, entities and collision"};
    }
    validatePackage(client);
    validatePackage(server);
    const auto clientHash = mapContentHash(writePackage(client, {}));
    const auto serverHash = mapContentHash(writePackage(server, {}));
    blake3_hasher hasher;
    blake3_hasher_init_derive_key(&hasher, "KinetiK map revision v3");
    blake3_hasher_update(&hasher, clientHash.data(), clientHash.size());
    blake3_hasher_update(&hasher, serverHash.data(), serverHash.size());
    return finishHash(hasher);
}

std::vector<std::byte> encodeMapPackage(const MapPackage& package)
{
    validatePackage(package);
    if (package.revision == Revision{}) {
        throw std::runtime_error{"Map package revision must be nonzero"};
    }
    auto packet = writePackage(package, package.revision);
    const auto offset = checksumOffset(*mapfb::GetSizePrefixedMapPackage(packet.data()), packet);
    const auto checksum = manifestChecksum(packet, offset);
    std::ranges::copy(checksum, packet.begin() + static_cast<std::ptrdiff_t>(offset));
    return packet;
}

MapPackage decodeMapPackage(std::span<const std::byte> bytes)
{
    if (bytes.size() < minPackageBytes || bytes.size() > maxMapPackageBytes) {
        throw std::runtime_error{"Invalid map package size"};
    }
    if (reinterpret_cast<std::uintptr_t>(bytes.data()) % alignof(mapfb::Instance) != 0) {
        const std::vector<std::byte> aligned{bytes.begin(), bytes.end()};
        return decodeMapPackage(aligned);
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
    const auto size = flatbuffers::ReadScalar<flatbuffers::uoffset_t>(data);
    flatbuffers::Verifier::Options options{};
    options.max_depth = 4;
    options.max_tables = maxMapEntities + 1;
    flatbuffers::Verifier verifier{data, bytes.size(), options};
    if (size != bytes.size() - sizeof(size) || !mapfb::VerifySizePrefixedMapPackageBuffer(verifier)) {
        throw std::runtime_error{"Invalid KMAP FlatBuffer"};
    }
    const auto& package = *mapfb::GetSizePrefixedMapPackage(data);
    if (package.version() != packageVersion) {
        throw std::runtime_error{"Unsupported map package version"};
    }
    if (readBytes(*package.checksum()->bytes()) != manifestChecksum(bytes, checksumOffset(package, bytes))) {
        throw std::runtime_error{"Map package manifest checksum mismatch"};
    }
    return readPackage(package);
}

MapPackage readMapPackage(const std::filesystem::path& path)
{
    const auto bytes = core::readBoundedFile(path, minPackageBytes, maxMapPackageBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read map package within the size limit"};
    }
    return decodeMapPackage(*bytes);
}

CollisionAsset readMapCollision(const std::filesystem::path& directory, const MapPackage& manifest)
{
    auto collision = readCollisionAsset(directory / "collision.kcol");
    if (collision.mapId != manifest.mapId || collision.revision != manifest.collisionRevision) {
        throw std::runtime_error{"Map collision identity or revision does not match the manifest"};
    }
    for (const auto& box : collision.boxes) {
        if (!std::ranges::binary_search(manifest.entityIds, box.id)) {
            throw std::runtime_error{"Map collision references an unknown entity"};
        }
    }
    return collision;
}

} // namespace kinetik::serialization
