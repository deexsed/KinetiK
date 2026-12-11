#include <kinetik/serialization/map_package.hpp>

#include <kinetik/core/file.hpp>

#include "map_package_generated.h"

#include <blake3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kinetik::serialization {
namespace {

constexpr std::uint16_t packageVersion = 1;
constexpr std::size_t minPackageBytes = 16;
constexpr std::size_t maxPackageColors = 262'144;
static_assert(BLAKE3_OUT_LEN == Revision{}.size());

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
    if (package.target == MapTarget::server) {
        if (!package.collisionRevision || *package.collisionRevision == Revision{} ||
            !package.meshes.empty() || !package.instances.empty()) {
            throw std::runtime_error{"Invalid server map package contents"};
        }
        return;
    }
    if (package.target != MapTarget::client || package.collisionRevision ||
        package.meshes.size() > maxMapEntities || package.instances.size() > maxMapEntities ||
        !canonicalIds(package.meshes, &MapMesh::assetId) ||
        !canonicalIds(package.instances, &MapInstance::entityId)) {
        throw std::runtime_error{"Invalid client map package contents"};
    }

    std::size_t colorCount = 0;
    for (const auto& mesh : package.meshes) {
        if (mesh.contentHash == Revision{} || mesh.materialColors.size() > maxPackageColors - colorCount) {
            throw std::runtime_error{"Invalid map mesh resource hash or color count"};
        }
        colorCount += mesh.materialColors.size();
        for (const auto& color : mesh.materialColors) {
            if (!std::ranges::all_of(color, [](float channel) { return channel >= 0.0f && channel <= 1.0f; })) {
                throw std::runtime_error{"Invalid map mesh color"};
            }
        }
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
        std::vector<mapfb::LinearRgba> colors;
        colors.reserve(mesh.materialColors.size());
        for (const auto& [r, g, b, a] : mesh.materialColors) {
            colors.emplace_back(canonicalNumber(r), canonicalNumber(g), canonicalNumber(b), canonicalNumber(a));
        }
        const mapfb::Uuid assetId{wireBytes(mesh.assetId)};
        const mapfb::Digest contentHash{wireBytes(mesh.contentHash)};
        meshes.push_back(mapfb::CreateMesh(builder, &assetId, &contentHash, builder.CreateVectorOfStructs(colors)));
    }
    std::vector<mapfb::Instance> instances;
    instances.reserve(package.instances.size());
    for (const auto& instance : package.instances) {
        std::array<double, 16> transform{};
        std::ranges::transform(instance.worldFromModel, transform.begin(), canonicalNumber<double>);
        instances.emplace_back(mapfb::Uuid{wireBytes(instance.entityId)}, mapfb::Uuid{wireBytes(instance.assetId)},
                               flatbuffers::span<const double, 16>{transform.data(), transform.size()});
    }
    const mapfb::Uuid mapId{wireBytes(package.mapId)};
    const mapfb::Digest mapRevision{wireBytes(revision)};
    const mapfb::Digest checksum{};
    const auto collisionRevision = package.collisionRevision
        ? std::optional{mapfb::Digest{wireBytes(*package.collisionRevision)}} : std::nullopt;
    const auto target = package.target == MapTarget::server ? mapfb::Target::Server : mapfb::Target::Client;
    const auto wireEntities = builder.CreateVectorOfStructs(entityIds);
    const auto wireMeshes = builder.CreateVector(meshes);
    const auto wireInstances = builder.CreateVectorOfStructs(instances);
    const auto root = mapfb::CreateMapPackage(builder, packageVersion, target, &mapId, &mapRevision, &checksum,
                                              wireEntities, collisionRevision ? &*collisionRevision : nullptr,
                                              wireMeshes, wireInstances);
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
    if (const auto* collision = source.collision_revision()) {
        result.collisionRevision = readBytes(*collision->bytes());
    }
    const auto& entityIds = *source.entity_ids();
    const auto& meshes = *source.meshes();
    const auto& instances = *source.instances();
    if (entityIds.size() > maxMapEntities || meshes.size() > maxMapEntities || instances.size() > maxMapEntities) {
        throw std::runtime_error{"Map package record count exceeds its limit"};
    }
    result.entityIds.reserve(entityIds.size());
    for (const auto* id : entityIds) {
        result.entityIds.push_back(readBytes(*id->bytes()));
    }
    std::size_t colorCount = 0;
    result.meshes.reserve(meshes.size());
    for (const auto* mesh : meshes) {
        const auto& colors = *mesh->material_colors();
        if (colors.size() > maxPackageColors - colorCount) {
            throw std::runtime_error{"Map package material color count exceeds its limit"};
        }
        colorCount += colors.size();
        MapMesh decoded{readBytes(*mesh->asset_id()->bytes()), readBytes(*mesh->content_hash()->bytes()), {}};
        decoded.materialColors.reserve(colors.size());
        for (const auto* color : colors) {
            decoded.materialColors.push_back({color->r(), color->g(), color->b(), color->a()});
        }
        result.meshes.push_back(std::move(decoded));
    }
    result.instances.reserve(instances.size());
    for (const auto* instance : instances) {
        MapInstance decoded{readBytes(*instance->entity_id().bytes()), readBytes(*instance->asset_id().bytes()), {}};
        std::ranges::copy(*instance->world_from_model(), decoded.worldFromModel.begin());
        result.instances.push_back(decoded);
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
        client.mapId != server.mapId || client.entityIds != server.entityIds) {
        throw std::runtime_error{"Client and server map metadata must describe the same map and entities"};
    }
    validatePackage(client);
    validatePackage(server);
    const auto clientHash = mapContentHash(writePackage(client, {}));
    const auto serverHash = mapContentHash(writePackage(server, {}));
    blake3_hasher hasher;
    blake3_hasher_init_derive_key(&hasher, "KinetiK map revision v1");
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

} // namespace kinetik::serialization
