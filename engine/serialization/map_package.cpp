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

constexpr std::uint16_t packageVersion = 9;
constexpr std::size_t minPackageBytes = 16;
constexpr std::size_t maxPackageMaterials = 131'072;
constexpr auto noTexture = std::numeric_limits<std::uint32_t>::max();
constexpr std::array textureRoles{TextureRole::baseColor, TextureRole::metallicRoughness,
                                  TextureRole::normal, TextureRole::emissive, TextureRole::occlusion};
static_assert(BLAKE3_OUT_LEN == Revision{}.size());
static_assert(std::tuple_size_v<decltype(MeshMaterial::textures)> == textureRoles.size());
static_assert(maxMapTextures < noTexture);
static_assert(world::maxSegmentDebris <= std::numeric_limits<std::uint8_t>::max());
static_assert(static_cast<std::uint8_t>(AlphaMode::opaque) == static_cast<std::uint8_t>(mapfb::AlphaMode::Opaque));
static_assert(static_cast<std::uint8_t>(AlphaMode::mask) == static_cast<std::uint8_t>(mapfb::AlphaMode::Mask));
static_assert(static_cast<std::uint8_t>(AlphaMode::blend) == static_cast<std::uint8_t>(mapfb::AlphaMode::Blend));

template<class T>
bool canonicalIds(const auto& records, T projection)
{
    return std::ranges::is_sorted(records, {}, projection) &&
        std::ranges::adjacent_find(records, {}, projection) == records.end() &&
        std::ranges::none_of(records, [](const core::Uuid& id) { return id == core::Uuid{}; }, projection);
}

void validatePhysics(const MapPackage& package)
{
    if (package.mapId == core::Uuid{} || package.entityIds.size() > maxMapEntities ||
        !canonicalIds(package.entityIds, std::identity{})) {
        throw std::runtime_error{"Invalid map or entity UUID table"};
    }
    if (package.collisionRevision == Revision{}) {
        throw std::runtime_error{"Map collision revision must be nonzero"};
    }
    const auto& materials = package.physicsMaterials;
    if (package.bodies.size() > maxCollisionBoxes || materials.size() > package.bodies.size() ||
        !canonicalIds(package.bodies, &MapBody::entityId)) {
        throw std::runtime_error{"Invalid map physics table sizes or body UUIDs"};
    }
    std::vector<bool> used(materials.size());
    for (const auto& body : package.bodies) {
        if (!std::ranges::binary_search(package.entityIds, body.entityId)) {
            throw std::runtime_error{"Map body references an unknown entity"};
        }
        static_cast<void>(mapRigidBody(package, body));
        if (body.segment && (body.motion != world::MotionType::staticBody ||
                             !world::validDestructibleSegment(*body.segment))) {
            throw std::runtime_error{"Invalid map destructible segment settings or motion"};
        }
        used[body.materialIndex] = true;
    }
    // Check all numeric fields before ordering, since NaN breaks strict weak ordering.
    if (!std::ranges::all_of(used, std::identity{}) || !std::ranges::is_sorted(materials) ||
        std::ranges::adjacent_find(materials) != materials.end()) {
        throw std::runtime_error{"Map physics materials must be referenced, unique and ordered"};
    }
}

void validatePackage(const MapPackage& package)
{
    validatePhysics(package);
    if (package.target == MapTarget::server) {
        if (!package.meshes.empty() || !package.instances.empty() || !package.textures.empty() ||
            package.lighting != world::Lighting{}) {
            throw std::runtime_error{"Invalid server map package contents"};
        }
        return;
    }
    if (package.target != MapTarget::client || !world::validLighting(package.lighting) ||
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
            if (!validMeshMaterialOcclusionBinding(material)) {
                throw std::runtime_error{"Map mesh material with nonzero occlusion strength requires an occlusion texture binding"};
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
        if (instance.finish && !world::validSurfaceFinish(*instance.finish)) {
            throw std::runtime_error{"Invalid map surface finish"};
        }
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

mapfb::Motion wireMotion(world::MotionType motion)
{
    switch (motion) {
    case world::MotionType::staticBody: return mapfb::Motion::Static;
    case world::MotionType::dynamic: return mapfb::Motion::Dynamic;
    case world::MotionType::kinematic: return mapfb::Motion::Kinematic;
    }
    throw std::runtime_error{"Unknown map body motion"};
}

world::MotionType readMotion(mapfb::Motion motion)
{
    switch (motion) {
    case mapfb::Motion::Static: return world::MotionType::staticBody;
    case mapfb::Motion::Dynamic: return world::MotionType::dynamic;
    case mapfb::Motion::Kinematic: return world::MotionType::kinematic;
    default: throw std::runtime_error{"Unknown map body motion"};
    }
}

mapfb::TextureRole wireRole(TextureRole role)
{
    switch (role) {
    case TextureRole::baseColor: return mapfb::TextureRole::BaseColor;
    case TextureRole::metallicRoughness: return mapfb::TextureRole::MetallicRoughness;
    case TextureRole::normal: return mapfb::TextureRole::Normal;
    case TextureRole::emissive: return mapfb::TextureRole::Emissive;
    case TextureRole::occlusion: return mapfb::TextureRole::Occlusion;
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
    case mapfb::TextureRole::Occlusion: return TextureRole::occlusion;
    default: throw std::runtime_error{"Unknown map texture role"};
    }
}

mapfb::Material wireMaterial(const MeshMaterial& material)
{
    auto baseColor = material.baseColor;
    auto emissive = material.emissive;
    std::ranges::transform(baseColor, baseColor.begin(), canonicalNumber<float>);
    std::ranges::transform(emissive, emissive.begin(), canonicalNumber<float>);
    std::array<std::uint32_t, textureRoles.size()> textures{};
    std::ranges::transform(material.textures, textures.begin(), [](const auto& value) { return value.value_or(noTexture); });
    return mapfb::Material{flatbuffers::span<const float, 4>{baseColor.data(), baseColor.size()},
                           flatbuffers::span<const float, 3>{emissive.data(), emissive.size()},
                           canonicalNumber(material.metallic), canonicalNumber(material.roughness),
                           canonicalNumber(material.normalScale),
                           flatbuffers::span<const std::uint32_t, textureRoles.size()>{textures.data(), textures.size()},
                           canonicalNumber(material.alphaCutoff), canonicalNumber(material.occlusionStrength),
                           static_cast<mapfb::AlphaMode>(material.alphaMode)};
}

MeshMaterial readMaterial(const mapfb::Material& material)
{
    MeshMaterial decoded;
    std::ranges::copy(*material.base_color(), decoded.baseColor.begin());
    std::ranges::copy(*material.emissive(), decoded.emissive.begin());
    decoded.metallic = material.metallic();
    decoded.roughness = material.roughness();
    decoded.normalScale = material.normal_scale();
    decoded.alphaMode = static_cast<AlphaMode>(material.alpha_mode());
    decoded.alphaCutoff = material.alpha_cutoff();
    decoded.occlusionStrength = material.occlusion_strength();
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
                               flatbuffers::span<const double, 16>{transform.data(), transform.size()},
                               static_cast<std::uint8_t>(instance.finish ? 1 + static_cast<int>(*instance.finish) : 0));
    }
    std::vector<mapfb::Texture> textures;
    textures.reserve(package.textures.size());
    for (const auto& texture : package.textures) {
        textures.emplace_back(mapfb::Digest{wireBytes(texture.contentHash)}, wireRole(texture.role));
    }
    std::vector<mapfb::Body> bodies;
    bodies.reserve(package.bodies.size());
    for (const auto& body : package.bodies) {
        bodies.emplace_back(mapfb::Uuid{wireBytes(body.entityId)}, wireMotion(body.motion),
                            static_cast<std::uint8_t>(body.continuous), static_cast<std::uint8_t>(body.segment.has_value()),
                            static_cast<std::uint8_t>(body.segment ? body.segment->debrisCount : 0),
                            body.massKg, body.materialIndex, body.segment ? body.segment->health : 0);
    }
    std::vector<mapfb::PhysicsMaterial> physicsMaterials;
    physicsMaterials.reserve(package.physicsMaterials.size());
    for (const auto& material : package.physicsMaterials) {
        physicsMaterials.emplace_back(canonicalNumber(material.friction), canonicalNumber(material.restitution));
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
    const auto wireBodies = builder.CreateVectorOfStructs(bodies);
    const auto wirePhysicsMaterials = builder.CreateVectorOfStructs(physicsMaterials);
    const auto& light = package.lighting;
    const mapfb::Lighting lighting{canonicalNumber(light.azimuthDegrees), canonicalNumber(light.elevationDegrees),
                                   canonicalNumber(light.intensity), canonicalNumber(light.ambient),
                                   canonicalNumber(light.exposure)};
    const auto root = mapfb::CreateMapPackage(builder, packageVersion, target, &mapId, &mapRevision, &checksum,
                                              wireEntities, &collisionRevision,
                                              wireMeshes, wireInstances, wireTextures, wireBodies, wirePhysicsMaterials,
                                              package.target == MapTarget::client ? &lighting : nullptr);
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
    const auto* light = source.lighting();
    if ((light != nullptr) != (result.target == MapTarget::client)) {
        throw std::runtime_error{"Map lighting must be present only on the client"};
    }
    if (light) {
        result.lighting = {light->azimuth_degrees(), light->elevation_degrees(), light->intensity(),
                           light->ambient(), light->exposure()};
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
    const auto& bodies = *source.bodies();
    const auto& physicsMaterials = *source.physics_materials();
    if (entityIds.size() > maxMapEntities || meshes.size() > maxMapEntities || instances.size() > maxMapEntities ||
        textures.size() > maxMapTextures || bodies.size() > maxCollisionBoxes || bodies.size() > entityIds.size() ||
        physicsMaterials.size() > bodies.size()) {
        throw std::runtime_error{"Map package record count exceeds its limit"};
    }
    result.entityIds.reserve(entityIds.size());
    for (const auto* id : entityIds) {
        result.entityIds.push_back(readBytes(*id->bytes()));
    }
    result.bodies.reserve(bodies.size());
    for (const auto* body : bodies) {
        if (body->continuous() > 1) {
            throw std::runtime_error{"Invalid map body continuous flag"};
        }
        std::optional<world::DestructibleSegment> segment;
        if (body->segment_present() == 1) {
            segment = world::DestructibleSegment{body->segment_health(), body->segment_debris_count()};
        } else if (body->segment_present() != 0 || body->segment_health() != 0 || body->segment_debris_count() != 0) {
            throw std::runtime_error{"Invalid map segment presence flag or unused settings"};
        }
        result.bodies.push_back({readBytes(*body->entity_id().bytes()), readMotion(body->motion()),
                                 body->mass_kg(), body->continuous() != 0, body->material_index(), segment});
    }
    result.physicsMaterials.reserve(physicsMaterials.size());
    for (const auto* material : physicsMaterials) {
        result.physicsMaterials.push_back({material->friction(), material->restitution()});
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
        if (instance->finish()) {
            decoded.finish = static_cast<world::SurfaceFinish>(instance->finish() - 1);
        }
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

world::RigidBody mapRigidBody(const MapPackage& package, const MapBody& body)
{
    if (body.materialIndex >= package.physicsMaterials.size()) {
        throw std::runtime_error{"Map body references an unknown physics material"};
    }
    const auto& material = package.physicsMaterials[body.materialIndex];
    const world::RigidBody settings{body.motion, body.massKg, material.friction, material.restitution, body.continuous};
    if (!world::validRigidBody(settings)) {
        throw std::runtime_error{"Invalid map physics settings"};
    }
    return settings;
}

void setMapPhysics(MapPackage& package, const world::World& source)
{
    if (package.entityIds.size() > maxMapEntities || !canonicalIds(package.entityIds, std::identity{})) {
        throw std::runtime_error{"Invalid map entity UUID table"};
    }
    std::vector<MapBody> bodies;
    std::vector<MapPhysicsMaterial> perBody;
    source.forEach([&](const auto& entity, const auto& id) {
        if (!source.boxCollider(entity).value()) {
            return;
        }
        if (bodies.size() >= maxCollisionBoxes || !std::ranges::binary_search(package.entityIds, id)) {
            throw std::runtime_error{"Too many map bodies or missing collider entity"};
        }
        const auto settings = source.rigidBody(entity).value().value_or(world::RigidBody{});
        bodies.push_back({id, settings.motion, settings.massKg, settings.continuous, 0,
                          source.destructibleSegment(entity).value()});
        perBody.push_back({canonicalNumber(settings.friction), canonicalNumber(settings.restitution)});
    });
    auto materials = perBody;
    std::ranges::sort(materials);
    materials.erase(std::ranges::unique(materials).begin(), materials.end());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto found = std::ranges::lower_bound(materials, perBody[i]);
        bodies[i].materialIndex = static_cast<std::uint32_t>(found - materials.begin());
    }
    std::ranges::sort(bodies, {}, &MapBody::entityId);
    package.bodies = std::move(bodies);
    package.physicsMaterials = std::move(materials);
}

Revision computeMapRevision(const MapPackage& client, const MapPackage& server)
{
    if (client.target != MapTarget::client || server.target != MapTarget::server ||
        client.mapId != server.mapId || client.entityIds != server.entityIds ||
        client.collisionRevision != server.collisionRevision || client.bodies != server.bodies ||
        client.physicsMaterials != server.physicsMaterials) {
        throw std::runtime_error{"Client and server metadata must describe the same map, entities and physics"};
    }
    validatePackage(client);
    validatePackage(server);
    const auto clientHash = mapContentHash(writePackage(client, {}));
    const auto serverHash = mapContentHash(writePackage(server, {}));
    blake3_hasher hasher;
    blake3_hasher_init_derive_key(&hasher, "KinetiK map revision v9");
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

void validateMapCollision(const MapPackage& manifest, const CollisionAsset& collision)
{
    validatePhysics(manifest);
    if (manifest.revision == Revision{} || collision.mapId != manifest.mapId ||
        collision.revision != manifest.collisionRevision) {
        throw std::runtime_error{"Map collision identity or revision does not match the manifest"};
    }
    if (!std::ranges::equal(collision.boxes, manifest.bodies, {}, &StaticBox::id, &MapBody::entityId)) {
        throw std::runtime_error{"Map collision shapes and bodies must have matching entity UUIDs"};
    }
}

CollisionAsset readMapCollision(const std::filesystem::path& directory, const MapPackage& manifest)
{
    auto collision = readCollisionAsset(directory / "collision.kcol");
    validateMapCollision(manifest, collision);
    return collision;
}

} // namespace kinetik::serialization
