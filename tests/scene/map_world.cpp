#include <kinetik/serialization/map_world.hpp>

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace kinetik::serialization;
using namespace kinetik::world;
using kinetik::core::Uuid;

constexpr Uuid mapId{std::byte{1}};
constexpr Uuid wall{std::byte{2}};
constexpr Uuid visual{std::byte{3}};
constexpr Uuid falling{std::byte{4}};
constexpr Uuid platform{std::byte{5}};
constexpr DestructibleSegment segment{150, 3};

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void reject(const MapPackage& manifest, const CollisionAsset& collision)
{
    try {
        static_cast<void>(makeMapWorld(manifest, collision));
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"Invalid map world was published"};
}

void checkWorld(const World& world, const CollisionAsset& collision)
{
    std::size_t count = 0;
    world.forEach([&](const auto& entity, const Uuid& id) {
        require(world.find(id) == entity && !world.meshAsset(entity).value(), "Missing UUID or visual dependency");
        ++count;
    });
    const auto marker = world.find(visual).value();
    require(count == 4 && !world.localTransform(marker).value() && !world.boxCollider(marker).value() &&
                !world.rigidBody(marker).value(), "Nonphysical entity lost or assigned a body");
    constexpr std::array settings{
        RigidBody{MotionType::staticBody, 1, 0.25f, 0.75f, false},
        RigidBody{MotionType::dynamic, 25, 0.5f, 0.25f, true},
        RigidBody{MotionType::kinematic, 10, 0.25f, 0.75f, false}};
    for (std::size_t i = 0; i < settings.size(); ++i) {
        const auto& shape = collision.boxes.at(i);
        const auto entity = world.find(shape.id).value();
        const LocalTransform expected{.position = shape.center, .rotation = shape.rotation};
        require(world.localTransform(entity).value() == expected && !world.parent(entity).value() &&
                    world.boxCollider(entity).value() == shape.halfExtents, "World-space collision geometry changed");
        require(world.rigidBody(entity).value() == settings[i], "Body motion, mass, material or CCD changed");
        require(world.destructibleSegment(entity).value() == (shape.id == wall ? std::optional{segment} : std::nullopt),
                "Segment state mapped to the wrong fragment");
    }
}

void loadPhysicalMap()
{
    const std::array boxes{
        StaticBox{falling, {2, 5, -1}, {0.2f, 1.5f, 1}, {0, 0, 0, 1}},
        StaticBox{platform, {-5, 1, 2}, {1, 0.5f, 3}, {0, 1, 0, 0}},
        StaticBox{wall, {3, 1, 9}, {1, 2, 0.1f}, {0, 0, 0.6f, 0.8f}}};
    const auto collision = decodeCollisionAsset(encodeCollisionAsset(mapId, boxes).bytes);
    MapPackage server{};
    server.target = MapTarget::server;
    server.mapId = mapId;
    server.entityIds = {wall, visual, falling, platform};
    server.collisionRevision = collision.revision;
    server.physicsMaterials = {{0.25f, 0.75f}, {0.5f, 0.25f}};
    server.bodies = {{wall, MotionType::staticBody, 1, false, 0, segment},
                     {falling, MotionType::dynamic, 25, true, 1},
                     {platform, MotionType::kinematic, 10, false, 0}};
    auto client = server;
    client.target = MapTarget::client;
    client.lighting = {255, 12, 4, 0.1f, -1};
    client.meshes = {{visual, mapContentHash(visual), {}}};
    client.instances = {{visual, visual, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1}}};
    client.revision = server.revision = computeMapRevision(client, server);
    const auto first = makeMapWorld(decodeMapPackage(encodeMapPackage(server)), collision);
    const auto second = makeMapWorld(decodeMapPackage(encodeMapPackage(client)), collision);
    checkWorld(*first, collision);
    checkWorld(*second, collision);
    require(first->lighting() == Lighting{} && second->lighting() == client.lighting,
            "World reconstruction did not isolate client lighting");
    const auto firstWall = first->find(wall).value();
    require(!second->isAlive(firstWall), "Rebuilt maps shared entity handles");
    first->requestDestroy(firstWall).value();
    require(first->flush().value() == 1 && second->find(wall).has_value(), "A world mutation escaped its owner");

    auto bad = collision;
    bad.mapId = visual;
    reject(server, bad);
    bad = collision;
    bad.revision.front() ^= std::byte{1};
    reject(server, bad);
    bad = collision;
    bad.boxes.back().rotation = {};
    reject(server, bad);
    bad = collision;
    bad.boxes.back().halfExtents[1] = std::numeric_limits<float>::infinity();
    reject(server, bad);
    bad = collision;
    bad.boxes.pop_back();
    reject(server, bad);
    auto invalid = server;
    invalid.bodies.front().motion = MotionType::kinematic;
    reject(invalid, collision);
    invalid = server;
    invalid.bodies.back().materialIndex = 2;
    reject(invalid, collision);
    invalid = server;
    invalid.entityIds.back() = falling;
    reject(invalid, collision);
    checkWorld(*makeMapWorld(server, collision), collision);
}

} // namespace

int main() try
{
    loadPhysicalMap();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
