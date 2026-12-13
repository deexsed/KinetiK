#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using kinetik::core::Uuid;
using kinetik::world::DestructibleSegment;
using kinetik::world::MotionType;
using kinetik::world::RigidBody;
using namespace kinetik::serialization;

constexpr Uuid mapId{std::byte{1}};
constexpr Uuid entityId{std::byte{2}};
constexpr Uuid assetId{std::byte{3}};
constexpr Revision sharedColorHash{std::byte{1}};
constexpr Revision metallicRoughnessHash{std::byte{2}};
constexpr Revision normalHash{std::byte{3}};
constexpr std::array<double, 16> transform{
    1, 0, 0, 0,
    0, 1, 0, 0,
    0, 0, 1, 0,
    4, 5, 6, 1,
};

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

void expectRejected(const auto& operation, std::string_view caseName, std::string_view reason = {})
{
    try {
        operation();
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(reason), error.what());
        return;
    }
    throw std::runtime_error{"Map package accepted " + std::string{caseName}};
}

void verifyRevision(const MapPackage& client, const MapPackage& server)
{
    const auto revision = client.revision;
    require(revision != Revision{} && revision == server.revision && revision == computeMapRevision(client, server),
            "Map targets did not share a stable revision");

    auto changedClient = client;
    changedClient.lighting = {190, 17, 3.5f, 0.125f, -2.5f};
    require(computeMapRevision(changedClient, server) != revision &&
                decodeMapPackage(encodeMapPackage(changedClient)) == changedClient,
            "Client lighting was lost from the revision or roundtrip");
    changedClient = client;
    for (const auto finish : kinetik::world::surfaceFinishes) {
        changedClient.instances.front().finish = finish;
        require(revision != computeMapRevision(changedClient, server) &&
                decodeMapPackage(encodeMapPackage(changedClient)) == changedClient,
                "Surface finish lost from revision or roundtrip");
    }
    changedClient = client;
    changedClient.instances.front().worldFromModel[1] = -0.0;
    changedClient.lighting.exposure = -0.0f;
    changedClient.meshes.front().materials.front().emissive[0] = -0.0f;
    require(revision == computeMapRevision(changedClient, server), "Negative zero changed the map revision");
    require(encodeMapPackage(client) == encodeMapPackage(changedClient), "Negative zero changed the encoded package");
    changedClient.meshes.front().materials.front().baseColor[0] = 0.75f;
    require(revision != computeMapRevision(changedClient, server), "Client material did not affect the map revision");
    changedClient = client;
    changedClient.textures.back().contentHash = Revision{std::byte{4}};
    require(revision != computeMapRevision(changedClient, server), "Client texture content did not affect the map revision");

    auto changedServer = server;
    changedServer.collisionRevision = mapContentHash(entityId);
    expectRejected([&] { static_cast<void>(computeMapRevision(client, changedServer)); }, "different collision revisions");
    changedClient = client;
    changedClient.collisionRevision = changedServer.collisionRevision;
    require(revision != computeMapRevision(changedClient, changedServer), "Collision did not affect the map revision");
    changedClient = client;
    changedServer = server;
    changedClient.bodies.front().massKg = 7;
    expectRejected([&] { static_cast<void>(computeMapRevision(changedClient, server)); }, "different body settings");
    changedServer.bodies = changedClient.bodies;
    require(revision != computeMapRevision(changedClient, changedServer), "Body mass did not affect the map revision");
    changedClient = client;
    changedServer = server;
    changedServer.physicsMaterials.front().restitution = 0.75f;
    expectRejected([&] { static_cast<void>(computeMapRevision(client, changedServer)); }, "different physics materials");
    changedClient.physicsMaterials = changedServer.physicsMaterials;
    require(revision != computeMapRevision(changedClient, changedServer), "Physics material did not affect revision");
    changedServer = server;
    changedServer.entityIds.clear();
    expectRejected([&] { static_cast<void>(computeMapRevision(client, changedServer)); }, "different entity tables");
    expectRejected([&] { static_cast<void>(computeMapRevision(server, client)); }, "swapped map targets");
}

void verifyMaterialAlpha(const MapPackage& client, const MapPackage& server)
{
    const auto defaults = decodeMapPackage(encodeMapPackage(client)).meshes.front().materials.front();
    require(defaults.alphaMode == AlphaMode::opaque && defaults.alphaCutoff == 0.5f,
            "Default material alpha settings changed during roundtrip");

    auto changed = client;
    auto& material = changed.meshes.front().materials.front();
    material.alphaMode = AlphaMode::mask;
    const auto maskRevision = computeMapRevision(changed, server);
    require(maskRevision != client.revision, "Alpha mode did not affect the map revision");
    material.alphaCutoff = 1.25f;
    require(computeMapRevision(changed, server) != maskRevision, "Alpha cutoff did not affect the map revision");
    require(decodeMapPackage(encodeMapPackage(changed)) == changed, "Masked material changed during roundtrip");

    material.alphaMode = AlphaMode::blend;
    require(decodeMapPackage(encodeMapPackage(changed)) == changed, "Blended material changed during roundtrip");

    material.alphaMode = AlphaMode::mask;
    material.alphaCutoff = 0.0f;
    const auto zeroBytes = encodeMapPackage(changed);
    material.alphaCutoff = -0.0f;
    require(zeroBytes == encodeMapPackage(changed), "Negative zero alpha cutoff changed the encoded package");

    for (const auto cutoff : {-0.1f, std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity()}) {
        material.alphaCutoff = cutoff;
        expectRejected([&] { static_cast<void>(encodeMapPackage(changed)); }, "invalid alpha cutoff", "material factors");
    }
    material.alphaCutoff = 0.5f;
    material.alphaMode = static_cast<AlphaMode>(255);
    expectRejected([&] { static_cast<void>(encodeMapPackage(changed)); }, "unknown alpha mode", "material factors");
}

void verifyMaterialOcclusion(const MapPackage& client, const MapPackage& server)
{
    constexpr auto occlusionSlot = static_cast<std::size_t>(TextureRole::occlusion);
    auto changed = client;
    auto& packed = changed.meshes.front().materials.front();
    packed.occlusionStrength = -0.0f;
    require(encodeMapPackage(changed) == encodeMapPackage(client),
            "Negative zero occlusion strength changed package bytes");

    packed.occlusionStrength = 0.75f;
    require(computeMapRevision(changed, server) != client.revision, "Occlusion strength did not affect map revision");
    require(decodeMapPackage(encodeMapPackage(changed)) == changed, "Packed occlusion changed during roundtrip");

    auto& separate = changed.meshes.front().materials.back();
    separate.occlusionStrength = 1.0f;
    expectRejected([&] { static_cast<void>(encodeMapPackage(changed)); }, "occlusion without a binding",
                   "occlusion texture binding");
    separate.textures[occlusionSlot] = static_cast<std::uint32_t>(changed.textures.size());
    changed.textures.emplace_back(Revision{std::byte{4}}, TextureRole::occlusion);
    require(decodeMapPackage(encodeMapPackage(changed)) == changed, "Separate occlusion changed during roundtrip");

    packed.textures[occlusionSlot] = separate.textures[occlusionSlot];
    require(decodeMapPackage(encodeMapPackage(changed)) == changed, "Dual occlusion bindings changed during roundtrip");
    separate.textures[occlusionSlot] = 0;
    expectRejected([&] { static_cast<void>(encodeMapPackage(changed)); }, "occlusion with a mismatched texture role",
                   "texture reference or role");

    changed = client;
    for (const auto strength : {-0.1f, 1.1f, std::numeric_limits<float>::quiet_NaN(),
                                std::numeric_limits<float>::infinity()}) {
        changed.meshes.front().materials.front().occlusionStrength = strength;
        expectRejected([&] { static_cast<void>(encodeMapPackage(changed)); }, "invalid occlusion strength", "material factors");
    }
}

void verifyCollision(const std::filesystem::path& directory, MapPackage client, MapPackage server)
{
    const std::array boxes{StaticBox{entityId, {4, 5, 6}, {1, 2, 3}, {0, 0, 0.6f, 0.8f}}};
    const auto encoded = encodeCollisionAsset(mapId, boxes);
    std::ofstream file{directory / "collision.kcol", std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char*>(encoded.bytes.data()), static_cast<std::streamsize>(encoded.bytes.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write KCOL fixture");
    client.collisionRevision = server.collisionRevision = encoded.revision;
    client.revision = server.revision = computeMapRevision(client, server);
    for (const auto* target : {&client, &server}) {
        const auto manifest = decodeMapPackage(encodeMapPackage(*target));
        require(std::ranges::equal(readMapCollision(directory, manifest).boxes, boxes), "Collider transform changed");
        auto different = manifest;
        different.mapId = assetId;
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "a foreign map", "identity");
        different = manifest;
        different.collisionRevision.front() ^= std::byte{1};
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "a stale collision", "revision");
        different = manifest;
        different.entityIds.clear();
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "an orphan box", "unknown entity");
        different = manifest;
        different.bodies.clear();
        different.physicsMaterials.clear();
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "a shape without a body",
                       "matching entity UUIDs");
        different = manifest;
        different.entityIds.push_back(assetId);
        different.bodies.front().entityId = assetId;
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "a body on a different entity",
                       "matching entity UUIDs");
        different.bodies.insert(different.bodies.begin(), manifest.bodies.front());
        expectRejected([&] { static_cast<void>(readMapCollision(directory, different)); }, "a body without a shape",
                       "matching entity UUIDs");
    }
}

void verifyRoundtrip(const std::filesystem::path& path, const MapPackage& client, const MapPackage& server)
{
    const auto clientBytes = encodeMapPackage(client);
    const auto serverBytes = encodeMapPackage(server);
    require(client == decodeMapPackage(clientBytes), "Client map payload changed during roundtrip");
    require(server == decodeMapPackage(serverBytes), "Server map payload changed during roundtrip");
    require(clientBytes == encodeMapPackage(decodeMapPackage(clientBytes)), "Client serialization is not canonical");

    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char*>(clientBytes.data()), static_cast<std::streamsize>(clientBytes.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write KMAP fixture");
    require(client == readMapPackage(path), "KMAP load failed on a Unicode path");

    std::vector<std::byte> unaligned(1);
    unaligned.insert(unaligned.end(), clientBytes.begin(), clientBytes.end());
    require(client == decodeMapPackage(std::span{unaligned}.subspan(1)), "Unaligned map input decoded incorrectly");

    auto invalid = clientBytes;
    invalid[8] ^= std::byte{1};
    expectRejected([&] { static_cast<void>(decodeMapPackage(invalid)); }, "an invalid KMAP identifier");
    invalid = clientBytes;
    const auto hash = std::ranges::search(invalid, client.meshes.front().contentHash);
    require(!hash.empty(), "Cannot find the mesh digest in the KMAP fixture");
    *hash.begin() ^= std::byte{1};
    expectRejected([&] { static_cast<void>(decodeMapPackage(invalid)); }, "a corrupted mesh digest", "checksum");
    invalid = clientBytes;
    invalid.push_back(std::byte{});
    expectRejected([&] { static_cast<void>(decodeMapPackage(invalid)); }, "trailing bytes");
    invalid.resize(clientBytes.size() - 1);
    expectRejected([&] { static_cast<void>(decodeMapPackage(invalid)); }, "truncated bytes");
}

void verifyPhysicsTables(const MapPackage& server)
{
    using kinetik::world::World;
    constexpr Uuid drivenId{std::byte{4}};
    constexpr Uuid fixedId{std::byte{5}};
    constexpr Uuid visualOnlyId{std::byte{6}};
    constexpr RigidBody moving{MotionType::dynamic, 15, 0.25f, 0.75f, true};
    constexpr RigidBody driven{MotionType::kinematic, 30, 0.25f, 0.75f, false};
    constexpr RigidBody fixed{MotionType::staticBody, 1, 0.25f, 0.1f, false};
    constexpr DestructibleSegment fragile{1, 0};
    constexpr DestructibleSegment strong{kinetik::world::maxSegmentHealth, kinetik::world::maxSegmentDebris};
    World source;
    const auto box = [&](const Uuid& id) {
        const auto entity = source.create(id).value();
        source.setLocalTransform(entity, {}).value();
        source.setBoxCollider(entity, kinetik::world::BoxHalfExtents{1, 2, 3}).value();
        return entity;
    };
    source.setRigidBody(box(drivenId), driven).value();
    source.setDestructibleSegment(box(entityId), fragile).value();
    const auto wall = box(fixedId);
    source.setRigidBody(wall, fixed).value();
    source.setDestructibleSegment(wall, strong).value();
    source.setRigidBody(box(assetId), moving).value();
    static_cast<void>(source.create(visualOnlyId).value());
    auto package = server;
    expectRejected([&] { setMapPhysics(package, source); }, "colliders omitted from entity IDs");
    require(package == server, "Failed extraction changed existing physics tables");
    package.entityIds = {entityId, assetId, drivenId, fixedId, visualOnlyId};
    setMapPhysics(package, source);
    require(package.physicsMaterials == std::vector<MapPhysicsMaterial>{{0.25f, 0.1f}, {0.25f, 0.75f}, {0.5f, 0}},
            "Physics materials were not deduplicated and ordered");
    require(package.bodies.size() == 4 && package.bodies[0].entityId == entityId &&
                package.bodies[1].entityId == assetId && package.bodies[2].entityId == drivenId &&
                package.bodies[3].entityId == fixedId, "Body extraction ignored colliders or entity order");
    auto client = package;
    client.target = MapTarget::client;
    client.revision = package.revision = computeMapRevision(client, package);
    for (const auto* target : {&client, &package}) {
        const auto decoded = decodeMapPackage(encodeMapPackage(*target));
        require(decoded == *target && mapRigidBody(decoded, decoded.bodies[0]) == RigidBody{} &&
                    mapRigidBody(decoded, decoded.bodies[1]) == moving &&
                    mapRigidBody(decoded, decoded.bodies[2]) == driven &&
                    mapRigidBody(decoded, decoded.bodies[3]) == fixed,
                "Body settings or material bindings changed on roundtrip");
        require(decoded.bodies[0].segment == fragile && decoded.bodies[3].segment == strong &&
                    !decoded.bodies[1].segment && !decoded.bodies[2].segment,
                "Segment settings were lost or attached to the wrong UUID");
    }
    const auto verifyChange = [&](const auto& change) {
        auto changed = package;
        change(changed.bodies.front().segment);
        expectRejected([&] { static_cast<void>(computeMapRevision(client, changed)); },
                       "mismatched segment settings");
        auto both = client;
        both.bodies = changed.bodies;
        require(computeMapRevision(both, changed) != package.revision, "Segment change did not affect map revision");
    };
    verifyChange([](auto& segment) { segment.reset(); });
    verifyChange([](auto& segment) { ++segment->health; });
    verifyChange([](auto& segment) { ++segment->debrisCount; });
    for (const auto segment : {DestructibleSegment{0, 0}, DestructibleSegment{kinetik::world::maxSegmentHealth + 1, 0},
                               DestructibleSegment{1, kinetik::world::maxSegmentDebris + 1},
                               DestructibleSegment{1, 256}}) {
        auto bad = package;
        bad.bodies.front().segment = segment;
        expectRejected([&] { static_cast<void>(encodeMapPackage(bad)); }, "invalid segment limits", "segment");
    }
    for (const auto motion : {MotionType::dynamic, MotionType::kinematic}) {
        auto bad = client;
        bad.bodies.front().motion = motion;
        expectRejected([&] { static_cast<void>(encodeMapPackage(bad)); }, "a moving segment", "segment");
    }
    auto invalid = package;
    std::ranges::reverse(invalid.bodies);
    expectRejected([&] { static_cast<void>(encodeMapPackage(invalid)); }, "unordered bodies");
    invalid = package;
    std::ranges::reverse(invalid.physicsMaterials);
    expectRejected([&] { static_cast<void>(encodeMapPackage(invalid)); }, "unordered physics materials");
    invalid = package;
    invalid.physicsMaterials[1] = invalid.physicsMaterials[0];
    expectRejected([&] { static_cast<void>(encodeMapPackage(invalid)); }, "duplicate physics materials");
    invalid = package;
    invalid.bodies.back().materialIndex = 1;
    expectRejected([&] { static_cast<void>(encodeMapPackage(invalid)); }, "unreferenced physics material");
    invalid = package;
    invalid.physicsMaterials.back().restitution = -0.0f;
    require(encodeMapPackage(invalid) == encodeMapPackage(package), "Negative zero changed material bytes");
    source.setDestructibleSegment(wall, std::nullopt).value();
    setMapPhysics(package, source);
    require(!package.bodies.back().segment && package.bodies.front().segment == fragile,
            "Refreshing physics after segment removal retained obsolete settings");
    setMapPhysics(package, World{});
    require(package.bodies.empty() && package.physicsMaterials.empty(), "Empty world retained previous physics");
}

void verifyInvalidPackages(const MapPackage& client, const MapPackage& server)
{
    const auto rejectsChange = [](MapPackage package, const auto& modify, std::string_view caseName) {
        modify(package);
        expectRejected([&] { static_cast<void>(encodeMapPackage(package)); }, caseName);
    };
    rejectsChange(client, [](auto& package) { package.revision = {}; }, "a zero revision");
    rejectsChange(server, [](auto& package) { package.lighting.exposure = 2; }, "server lighting");
    rejectsChange(client, [](auto& package) { package.lighting.elevationDegrees = 4; }, "sun below range");
    rejectsChange(client, [](auto& package) {
        package.lighting.ambient = std::numeric_limits<float>::quiet_NaN();
    }, "non-finite client lighting");
    rejectsChange(client, [](auto& package) { package.entityIds.push_back(mapId); }, "unsorted entities");
    rejectsChange(client, [](auto& package) { package.entityIds.push_back(entityId); }, "duplicate entities");
    rejectsChange(client, [](auto& package) { package.instances.front().assetId = mapId; }, "an unknown mesh");
    rejectsChange(client, [](auto& package) {
        package.instances.front().finish = static_cast<kinetik::world::SurfaceFinish>(255);
    }, "an unknown surface finish");
    rejectsChange(client, [](auto& package) { package.instances.front().entityId = mapId; }, "an unknown entity");
    rejectsChange(client, [](auto& package) { package.instances.clear(); }, "an unused mesh");
    rejectsChange(client, [](auto& package) {
        package.instances.front().worldFromModel[9] = std::numeric_limits<double>::infinity();
    }, "a non-finite transform");
    rejectsChange(client, [](auto& package) { package.instances.front().worldFromModel[15] = 0; }, "a non-affine transform");
    rejectsChange(client, [](auto& package) { package.collisionRevision = {}; }, "missing client collision");
    rejectsChange(server, [](auto& package) { package.collisionRevision = {}; }, "missing server collision");
    rejectsChange(server, [](auto& package) { package.bodies.front().entityId = mapId; }, "an unknown body owner");
    rejectsChange(client, [](auto& package) { package.bodies.push_back(package.bodies.front()); }, "duplicate bodies");
    rejectsChange(client, [](auto& package) { package.bodies.front().materialIndex = 1; }, "invalid material index");
    rejectsChange(server, [](auto& package) { package.bodies.front().motion = static_cast<MotionType>(42); },
                  "an unknown motion type");
    rejectsChange(client, [](auto& package) { package.bodies.front().massKg = 0; }, "zero mass");
    rejectsChange(server, [](auto& package) {
        package.physicsMaterials.front().friction = std::numeric_limits<float>::quiet_NaN();
    }, "nonfinite friction");
    rejectsChange(client, [](auto& package) { package.physicsMaterials.front().restitution = 1.01f; },
                  "out-of-bounds restitution");
    rejectsChange(server, [&client](auto& package) { package.meshes = client.meshes; }, "a mesh in a server package");
    rejectsChange(server, [&client](auto& package) { package.textures = client.textures; }, "a texture in a server package");
    rejectsChange(client, [](auto& package) { package.target = static_cast<MapTarget>(3); }, "an unknown target");
    rejectsChange(client, [](auto& package) {
        package.meshes.front().materials.front().textures[0] = static_cast<std::uint32_t>(package.textures.size());
    }, "a texture index outside the table");
    rejectsChange(client, [](auto& package) { package.meshes.front().materials.front().textures[0] = 1; },
                  "an emissive reference in the base color slot");
    rejectsChange(client, [](auto& package) { package.meshes.front().materials.front().textures[0].reset(); },
                  "an unreferenced texture");
    rejectsChange(client, [](auto& package) { package.textures.front().role = static_cast<TextureRole>(255); },
                  "an unknown texture role");
    rejectsChange(client, [](auto& package) { package.textures.front().contentHash = {}; }, "a zero texture digest");
    rejectsChange(client, [](auto& package) { package.textures.push_back(package.textures.back()); },
                  "duplicates in the texture table");
    rejectsChange(client, [](auto& package) { std::ranges::reverse(package.textures); }, "an unsorted texture table");
    rejectsChange(client, [](auto& package) {
        package.meshes.front().materials.front().normalScale = std::numeric_limits<float>::quiet_NaN();
    }, "a non-finite normal scale");
    rejectsChange(client, [](auto& package) { package.meshes.front().materials.front().roughness = 1.5f; },
                  "roughness outside the unit interval");
    auto tooManyTextures = client;
    tooManyTextures.textures.resize(maxMapTextures + 1);
    expectRejected([&] { static_cast<void>(encodeMapPackage(tooManyTextures)); }, "too many textures",
                   "Invalid client map package contents");
}

void verifyEntityLimit(const Revision& revision)
{
    MapPackage full{MapTarget::client, mapId, revision, {}, mapContentHash(assetId), {}, {}, {}, {}, {}};
    const auto meshHash = mapContentHash(assetId);
    for (std::size_t i = 1; i <= maxMapEntities; ++i) {
        const Uuid id{std::byte(i / 256), std::byte(i % 256)};
        full.entityIds.push_back(id);
        full.meshes.push_back({id, meshHash, {}});
        full.instances.push_back({id, id, transform});
        full.bodies.push_back({id, MotionType::dynamic, 1, true, static_cast<std::uint32_t>(i - 1)});
        full.physicsMaterials.push_back({0, static_cast<float>(i) / static_cast<float>(maxMapEntities)});
    }
    require(full == decodeMapPackage(encodeMapPackage(full)), "The maximum client package did not roundtrip");
    full.entityIds.push_back(Uuid{std::byte{255}});
    expectRejected([&] { static_cast<void>(encodeMapPackage(full)); }, "too many entities");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected the KMAP fixture directory");
    const auto directory = std::filesystem::path{argv[1]};
    std::filesystem::create_directories(directory);
    const MeshMaterial material{{1, 0.5f, 0.25f, 1}, {0, 0.125f, 1}, 0.8f, 0.6f, 2.5f, {0, 2, 3, 1}};
    const std::vector<MapTexture> textures{{sharedColorHash, TextureRole::baseColor},
                                           {sharedColorHash, TextureRole::emissive},
                                           {metallicRoughnessHash, TextureRole::metallicRoughness},
                                           {normalHash, TextureRole::normal}};
    MapPackage client{MapTarget::client, mapId, {}, {entityId}, mapContentHash(assetId),
                      {{assetId, mapContentHash(mapId), {material, MeshMaterial{}}}},
                      {{entityId, assetId, transform}}, textures,
                      {{entityId, MotionType::dynamic, 1, true, 0}}, {{0.5f, 0}}};
    MapPackage server{MapTarget::server, mapId, {}, {entityId}, mapContentHash(assetId), {}, {}, {},
                      client.bodies, client.physicsMaterials};
    client.revision = server.revision = computeMapRevision(client, server);
    verifyRevision(client, server);
    verifyMaterialAlpha(client, server);
    verifyMaterialOcclusion(client, server);
    verifyCollision(directory, client, server);
    verifyRoundtrip(directory / std::filesystem::path{u8"Пакет карты 🧪.kmap"}, client, server);
    verifyInvalidPackages(client, server);
    verifyPhysicsTables(server);
    verifyEntityLimit(client.revision);
    std::cout << "Map package roundtrip, shared revision, Unicode path and input validation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
