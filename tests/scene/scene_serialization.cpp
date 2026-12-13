#include <kinetik/serialization/prefab.hpp>
#include <kinetik/serialization/scene.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using kinetik::core::parseUuid;
using kinetik::serialization::loadScene;
using kinetik::serialization::saveScene;
using kinetik::world::BoxHalfExtents;
using kinetik::world::LocalTransform;
using kinetik::world::MotionType;
using kinetik::world::RigidBody;
using kinetik::world::SurfaceFinish;
using kinetik::world::World;

constexpr std::string_view sceneId = "01234567-89ab-cdef-1234-567890abcdef";
constexpr std::string_view parentId = "90000000-0000-0000-0000-000000000001";
constexpr std::string_view childId = "10000000-0000-0000-0000-000000000001";
constexpr std::string_view emptyId = "20000000-0000-0000-0000-000000000001";
constexpr std::string_view namedId = "40000000-0000-0000-0000-000000000001";
constexpr std::string_view assetId = "30000000-0000-0000-0000-000000000001";
constexpr std::string_view validMesh = R"({"type":"kinetik.mesh","version":1,"asset":"30000000-0000-0000-0000-000000000001"})";
constexpr std::string_view validBox = R"({"type":"kinetik.box_collider","version":1,"halfExtents":[1,2,3]})";
constexpr std::string_view validBody = R"({"type":"kinetik.rigid_body","version":1,"motion":"dynamic",
                                          "massKg":42,"friction":0.25,"restitution":0.5,"continuous":true})";
constexpr std::string_view validName = R"({"type":"kinetik.name","version":1,"name":"Барьер 地図 🧪"})";
constexpr std::string_view entityName = "Барьер 地図 🧪";
constexpr BoxHalfExtents halfExtents{1, 2, 3};

constexpr std::string_view validJson = R"({
 "schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef","entities":[
 {"id":"10000000-0000-0000-0000-000000000001","components":[
 {"type":"kinetik.transform","version":1,"position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1],
 "parent":"90000000-0000-0000-0000-000000000001"}]},
 {"id":"90000000-0000-0000-0000-000000000001","components":[
 {"type":"kinetik.transform","version":1,"position":[1,0,0],"rotation":[0,0,0,1],"scale":[1,1,1],
 "parent":null}]}]})";

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

void write(const std::filesystem::path& path, std::string_view text)
{
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write scene fixture");
}

std::string replace(std::string_view text, std::string_view key, std::string_view value)
{
    const auto position = text.find(key);
    require(position != std::string_view::npos, "Cannot construct scene fixture");
    return std::string{text}.replace(position, key.size(), value);
}

void expectRejected(const std::filesystem::path& path, std::string_view text, std::string_view reason)
{
    write(path, text);
    try {
        static_cast<void>(loadScene(path));
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(reason), error.what());
        return;
    }
    throw std::runtime_error{"Scene accepted invalid data expected to fail with: " + std::string{reason}};
}

void lightingRoundtrip(const std::filesystem::path& path)
{
    using kinetik::world::Lighting;
    using kinetik::world::WorldError;
    write(path, validJson);
    auto loaded = loadScene(path);
    auto& source = *loaded.world;
    require(source.lighting() == Lighting{}, "Scene without lighting did not use defaults");
    constexpr Lighting lower{0, 5, 0, 0, -5};
    constexpr Lighting upper{360, 90, 20, 2, 5};
    source.setLighting(lower).value();
    const auto clone = source.clone();
    source.setLighting(upper).value();
    require(clone->lighting() == lower, "World clone lost or aliased lighting");
    source.forEach([&](const auto&, const auto&) {
        const auto result = source.setLighting(lower);
        require(!result && result.error() == WorldError::readInProgress, "Changed lighting during a read scope");
    });
    for (auto light : {Lighting{-1}, Lighting{361}, Lighting{0, 4}, Lighting{0, 91}, Lighting{0, 5, -1},
                       Lighting{0, 5, 21}, Lighting{0, 5, 0, -1}, Lighting{0, 5, 0, 3}, Lighting{0, 5, 0, 0, -6},
                       Lighting{0, 5, 0, 0, 6}, Lighting{std::numeric_limits<float>::quiet_NaN()},
                       Lighting{0, 5, std::numeric_limits<float>::infinity()}}) {
        const auto result = source.setLighting(light);
        require(!result && result.error() == WorldError::invalidLighting && source.lighting() == upper,
                "Invalid lighting changed the world");
    }
    std::ostringstream saved;
    saveScene(saved, loaded.id, source);
    write(path, saved.str());
    const auto restored = loadScene(path);
    require(restored.world->lighting() == upper, "Lighting changed after reopening a scene");
    std::ostringstream prefab;
    kinetik::serialization::savePrefab(prefab, restored.id, *restored.world);
    require(!prefab.view().contains("\"lighting\""), "Prefab retained scene-wide lighting");
    write(path, prefab.view());
    require(kinetik::serialization::loadPrefab(path).world->lighting() == Lighting{}, "Prefab changed scene lighting");
    std::ostringstream resaved;
    saveScene(resaved, restored.id, *restored.world);
    require(resaved.str() == saved.str(), "Lighting changed on second save");
    expectRejected(path, replace(saved.str(), "360.0", "361.0"), "Invalid scene lighting");
    expectRejected(path, replace(saved.str(), "360.0", "false"), "must be a number");
    expectRejected(path, replace(saved.str(), "azimuthDegrees", "azimuth"), "Invalid fields");
    expectRejected(path, replace(saved.str(), R"("lighting")", R"("lighting":null,"lighting")"), "Duplicate key");
}

void roundtrip(const std::filesystem::path& path)
{
    const auto id = parseUuid(sceneId);
    const auto rootUuid = parseUuid(parentId);
    const auto childUuid = parseUuid(childId);
    const auto emptyUuid = parseUuid(emptyId);
    const auto namedUuid = parseUuid(namedId);
    const auto assetUuid = parseUuid(assetId);
    World source;
    const auto root = source.create(rootUuid).value();
    static_cast<void>(source.create(emptyUuid).value());
    const auto named = source.create(namedUuid).value();
    const auto child = source.create(childUuid).value();

    const LocalTransform rootTransform{{1.0f, 2.0f, -3.5f}, {0.0f, 0.0f, 1.0f, 0.0f}, {2.0f, 3.0f, 4.0f}};
    const LocalTransform childTransform{{-12.25f, 0.0f, 71.5f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    source.setLocalTransform(root, rootTransform).value();
    source.setLocalTransform(child, childTransform).value();
    source.setParent(child, root).value();
    source.setMeshAsset(child, assetUuid).value();
    source.setBoxCollider(child, halfExtents).value();
    constexpr RigidBody body{MotionType::staticBody, 2, 0.2f, 0.3f};
    source.setRigidBody(child, body).value();
    source.setEntityName(child, std::string{entityName}).value();
    source.setEntityName(named, "Карта без Transform").value();

    std::ostringstream output;
    saveScene(output, id, source);
    const auto text = output.str();
    require(text.find("kinetik.transform") < text.find("kinetik.mesh") &&
                text.find("kinetik.mesh") < text.find("kinetik.box_collider") &&
                text.find("kinetik.box_collider") < text.find("kinetik.rigid_body") &&
                text.find("kinetik.rigid_body") < text.find("kinetik.name"),
            "Scene components are not in canonical order");
    require(text.find("\"id\": \"" + std::string{childId}) < text.find("\"id\": \"" + std::string{emptyId}) &&
                text.find("\"id\": \"" + std::string{emptyId}) < text.find("\"id\": \"" + std::string{parentId}),
            "Scene entity records are not sorted by UUID");
    write(path, text);
    const auto loaded = loadScene(path);
    const auto loadedChild = loaded.world->find(childUuid).value();
    const auto loadedRoot = loaded.world->find(rootUuid).value();
    const auto loadedEmpty = loaded.world->find(emptyUuid).value();
    const auto loadedNamed = loaded.world->find(namedUuid).value();
    require(loaded.id == id && !loaded.world->isAlive(child), "Scene load lost identity or accepted a foreign handle");
    require(loaded.world->localTransform(loadedChild).value() == childTransform &&
                loaded.world->localTransform(loadedRoot).value() == rootTransform &&
                !loaded.world->localTransform(loadedEmpty).value(),
            "Scene load changed the local transforms");
    require(loaded.world->parent(loadedChild).value() == loadedRoot && !loaded.world->parent(loadedRoot).value(),
            "Scene load failed to remap parents by UUID");
    require(loaded.world->meshAsset(loadedChild).value() == assetUuid &&
                !loaded.world->meshAsset(loadedEmpty).value(),
            "Scene load changed the mesh references");
    require(loaded.world->boxCollider(loadedChild).value() == halfExtents &&
                !loaded.world->boxCollider(loadedEmpty).value(),
            "Scene load changed the box colliders");
    require(loaded.world->rigidBody(loadedChild).value() == body && !loaded.world->rigidBody(loadedRoot).value(),
            "Scene load changed body settings or attached a body implicitly");
    loaded.world->setRigidBody(loadedChild, std::nullopt).value();
    require(source.rigidBody(child).value() == body, "Scene copy mutated its source");
    loaded.world->setRigidBody(loadedChild, body).value();
    require(loaded.world->entityName(loadedChild).value() == entityName &&
                loaded.world->entityName(loadedNamed).value() == "Карта без Transform" &&
                !loaded.world->localTransform(loadedNamed).value() && !loaded.world->entityName(loadedEmpty).value() &&
                !loaded.world->entityName(loadedRoot).value(),
            "Scene load changed entity names or treated the name as requiring a Transform");

    std::ostringstream savedAgain;
    saveScene(savedAgain, loaded.id, *loaded.world);
    require(savedAgain.str() == text, "Scene serialization was not canonical after roundtrip");
}

void finishRoundtrip(const std::filesystem::path& path)
{
    World source;
    const auto id = parseUuid(parentId);
    const auto root = source.create(id).value();
    source.setLocalTransform(root, {}).value();
    source.setMeshAsset(root, parseUuid(assetId)).value();
    const auto check = [&](std::optional<SurfaceFinish> finish, std::string_view wireName) {
        source.setSurfaceFinish(root, finish).value();
        std::ostringstream output;
        saveScene(output, parseUuid(sceneId), source);
        require(finish ? output.view().contains(wireName) : !output.view().contains("\"finish\""),
                "Mesh override did not use its stable wire name or was not omitted");
        write(path, output.view());
        const auto loaded = loadScene(path);
        require(loaded.world->surfaceFinish(loaded.world->find(id).value()).value() == finish,
                "Scene changed the mesh finish");
    };
    check(SurfaceFinish::chalk, "\"chalk\"");
    check(SurfaceFinish::clay, "\"clay\"");
    check(SurfaceFinish::graphite, "\"graphite\"");
    check(std::nullopt, {});
}

void prefabRoundtrip(const std::filesystem::path& path)
{
    using kinetik::core::Uuid;
    using kinetik::world::WorldError;

    const auto id = parseUuid(sceneId);
    const auto asset = parseUuid(assetId);
    World source;
    const auto root = source.create(parseUuid(parentId)).value();
    const auto noTransform = source.setMeshAsset(root, asset);
    require(!noTransform && noTransform.error() == WorldError::missingTransform,
            "World accepted a mesh without a Transform");
    const auto boxWithoutTransform = source.setBoxCollider(root, halfExtents);
    require(!boxWithoutTransform && boxWithoutTransform.error() == WorldError::missingTransform,
            "World accepted a box without a Transform");
    source.setLocalTransform(root, LocalTransform{}).value();
    const auto zeroUuid = source.setMeshAsset(root, Uuid{});
    require(!zeroUuid && zeroUuid.error() == WorldError::invalidUuid,
            "World accepted a zero mesh UUID");
    source.setMeshAsset(root, asset).value();
    source.setMeshAsset(root, std::nullopt).value();
    require(!source.meshAsset(root).value(), "World did not clear the mesh");
    source.setMeshAsset(root, asset).value();
    source.setSurfaceFinish(root, SurfaceFinish::graphite).value();
    source.setBoxCollider(root, halfExtents).value();
    constexpr RigidBody driven{MotionType::kinematic, 13, 1.25f, 0.9f};
    source.setEntityName(root, std::string{entityName}).value();
    for (const auto invalid : {0.0f, -1.0f, std::numeric_limits<float>::infinity(),
                               std::numeric_limits<float>::quiet_NaN()}) {
        const auto set = source.setBoxCollider(root, BoxHalfExtents{1, invalid, 3});
        require(!set && set.error() == WorldError::invalidCollider &&
                    source.boxCollider(root).value() == halfExtents,
                "World accepted an invalid extent or changed the existing collider");
    }
    source.setBoxCollider(root, std::nullopt).value();
    require(!source.boxCollider(root).value(), "World did not clear the collider");
    source.setBoxCollider(root, halfExtents).value();
    source.setRigidBody(root, driven).value();
    source.forEach([&](const auto& entity, const auto&) {
        const auto cleared = source.setMeshAsset(entity, std::nullopt);
        require(source.meshAsset(entity).value() == asset && !cleared && cleared.error() == WorldError::readInProgress,
                "Mesh access violated World traversal rules");
        const auto clearedBox = source.setBoxCollider(entity, std::nullopt);
        require(source.boxCollider(entity).value() == halfExtents &&
                    !clearedBox && clearedBox.error() == WorldError::readInProgress,
                "Collider access violated World traversal rules");
    });

    std::ostringstream output;
    kinetik::serialization::savePrefab(output, id, source);
    write(path, output.view());
    const auto loaded = kinetik::serialization::loadPrefab(path);
    const auto loadedRoot = loaded.world->find(parseUuid(parentId)).value();
    require(loaded.id == id && loaded.world->meshAsset(loadedRoot).value() == asset,
            "Prefab load changed its UUID or mesh reference");
    require(loaded.world->surfaceFinish(loadedRoot).value() == SurfaceFinish::graphite,
            "Prefab load changed the mesh finish");
    require(loaded.world->boxCollider(loadedRoot).value() == halfExtents,
            "Prefab load changed its box collider");
    require(loaded.world->rigidBody(loadedRoot).value() == driven,
            "Prefab load changed its rigid body");
    require(loaded.world->entityName(loadedRoot).value() == entityName,
            "Prefab load changed its UTF-8 name");
    std::ostringstream savedAgain;
    kinetik::serialization::savePrefab(savedAgain, loaded.id, *loaded.world);
    require(savedAgain.view() == output.view(), "Prefab serialization was not canonical after roundtrip");
}

void rigidBodyInput(const std::filesystem::path& path)
{
    const auto bodyAndBox = std::string{validBody} + "," + std::string{validBox};
    const auto scene = replace(validJson, R"("parent":null}])", R"("parent":null},)" + bodyAndBox + "]");
    write(path, scene);
    const auto loaded = loadScene(path);
    const auto entity = loaded.world->find(parseUuid(parentId)).value();
    constexpr RigidBody body{MotionType::dynamic, 42, 0.25f, 0.5f, true};
    require(loaded.world->rigidBody(entity).value() == body, "Body depends on component order");
    std::ostringstream output;
    saveScene(output, loaded.id, *loaded.world);
    write(path, output.view());
    const auto copy = loadScene(path);
    require(copy.world->rigidBody(copy.world->find(parseUuid(parentId)).value()).value() == body,
            "Dynamic body did not survive a save and reload");
    expectRejected(path, replace(scene, bodyAndBox, validBody), "requires a collider");
    expectRejected(path, replace(scene, validBox, bodyAndBox), "duplicate scene component");
    expectRejected(path, replace(scene, "dynamic", "unknown"), "Unknown rigid body motion");
    expectRejected(path, replace(scene, "true", "1"), "continuous boolean");
    expectRejected(path, replace(scene, "42", "false"), "must be a number");
    expectRejected(path, replace(scene, "42", "1e40"), "float range");
    expectRejected(path, replace(scene, "42", "0"), "Invalid rigid body");
    expectRejected(path, replace(scene, "0.25", "-1"), "Invalid rigid body");
    expectRejected(path, replace(scene, "0.5", "2"), "Invalid rigid body");
    expectRejected(path, replace(scene, "friction", "drag"), "Invalid fields");
    const auto child = replace(validJson, "}]", "}," + bodyAndBox + "]");
    expectRejected(path, child, "requires a root Transform");
}

void segmentInput(const std::filesystem::path& path)
{
    using kinetik::world::DestructibleSegment;
    constexpr std::string_view segment = R"({"type":"kinetik.destructible_segment","version":1,"health":72,"debrisCount":6})";
    const auto components = std::string{segment} + "," + std::string{validBox};
    const auto scene = replace(validJson, "}]", "}," + components + "]");
    write(path, scene);
    const auto loaded = loadScene(path);
    const auto root = loaded.world->find(parseUuid(parentId)).value();
    const auto sibling = loaded.world->create(parseUuid(emptyId)).value();
    loaded.world->setLocalTransform(sibling, {.position = {2, 0, 0}}).value();
    loaded.world->setParent(sibling, root).value();
    loaded.world->setBoxCollider(sibling, halfExtents).value();
    loaded.world->setRigidBody(sibling, RigidBody{}).value();
    loaded.world->setDestructibleSegment(sibling, DestructibleSegment{45, 0}).value();
    const auto verify = [&](const World& world) {
        const auto first = world.find(parseUuid(childId)).value();
        const auto second = world.find(parseUuid(emptyId)).value();
        require(world.destructibleSegment(first).value() == DestructibleSegment{72, 6} &&
                    world.destructibleSegment(second).value() == DestructibleSegment{45, 0} &&
                    world.parent(first).value() == world.find(parseUuid(parentId)) &&
                    world.parent(second).value() == world.parent(first).value() &&
                    !world.rigidBody(first).value() && world.rigidBody(second).value() == RigidBody{},
                "Segment identity, settings, hierarchy or static motion changed");
    };
    verify(*loaded.world);
    std::ostringstream saved;
    saveScene(saved, loaded.id, *loaded.world);
    write(path, saved.view());
    const auto restored = loadScene(path);
    verify(*restored.world);
    std::ostringstream prefab;
    kinetik::serialization::savePrefab(prefab, loaded.id, *restored.world);
    write(path, prefab.view());
    const auto placed = kinetik::serialization::loadPrefab(path);
    verify(*placed.world);
    std::ostringstream repeated;
    kinetik::serialization::savePrefab(repeated, placed.id, *placed.world);
    require(prefab.view() == repeated.view(), "Segment prefab output is not canonical");
    expectRejected(path, replace(scene, components, segment), "requires a static box collider");
    const auto moving = replace(validJson, R"("parent":null}])", R"("parent":null},)" + components + "," +
                                std::string{validBody} + "]");
    expectRejected(path, moving, "requires a static box collider");
    expectRejected(path, replace(scene, validBox, components), "duplicate scene component");
    expectRejected(path, replace(scene, "health", "unknown"), "Invalid fields");
    expectRejected(path, replace(scene, "72", "0"), "supported range");
    expectRejected(path, replace(scene, "72", "1000001"), "supported range");
    expectRejected(path, replace(scene, R"("debrisCount":6)", R"("debrisCount":33)"), "supported range");
    for (const auto invalid : {"-1", "true", "null", "1.5", "4294967297", R"("100")"}) {
        expectRejected(path, replace(scene, "72", invalid), "unsigned 32-bit integers");
    }
}

void nameComponent()
{
    using kinetik::world::WorldError;
    using kinetik::world::maxEntityNameBytes;
    World source;
    const auto entity = source.create(parseUuid(parentId)).value();
    require(source.entityName(entity).value() == std::nullopt, "New entity has an unexpected name");
    source.setEntityName(entity, std::string(maxEntityNameBytes - 4, 'a') + "🧪").value();
    const auto original = source.entityName(entity).value();
    require(original && original->size() == maxEntityNameBytes, "World rejected the exact UTF-8 byte limit");

    const std::vector<std::string> invalidNames{
        "", std::string(maxEntityNameBytes + 1, 'a'), std::string{"A\0B", 3}, "a\nb", "a\x7f", "a\xc2\x9f",
        "a\xe2\x80\xa8", "a\x80", "a\xe0\x80\x80", "a\xed\xa0\x80", "a\xf4\x90\x80\x80", "a\xf0\x9f\xa7",
    };
    for (const auto& name : invalidNames) {
        const auto result = source.setEntityName(entity, name);
        require(!result && result.error() == WorldError::invalidName && source.entityName(entity).value() == original,
                "Invalid UTF-8 name was accepted or changed the old name");
    }
    source.forEach([&](const auto& handle, const auto&) {
        const auto result = source.setEntityName(handle, std::nullopt);
        require(!result && result.error() == WorldError::readInProgress && source.entityName(handle).value() == original,
                "Name access violated World traversal rules");
    });
    source.setEntityName(entity, std::nullopt).value();
    source.setEntityName(entity, std::nullopt).value();
    require(source.entityName(entity).value() == std::nullopt, "World did not remove the name");
    World foreign;
    const auto write = foreign.setEntityName(entity, "foreign");
    const auto read = foreign.entityName(entity);
    require(!write && write.error() == WorldError::invalidEntity && !read && read.error() == WorldError::invalidEntity,
            "Foreign World accepted entity name access");
}

void rejectsInvalidInput(const std::filesystem::path& path)
{
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":1,\"schemaVersion\":1"),
                   "Duplicate key");
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":2"), "schema version");
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":1,\"extra\":null"), "Invalid fields");
    expectRejected(path, replace(validJson, sceneId, "00000000-0000-0000-0000-000000000000"), "UUID must be nonzero");
    expectRejected(path, replace(validJson, "\"id\":\"90000000-0000-0000-0000-000000000001\"",
                                 "\"id\":\"10000000-0000-0000-0000-000000000001\""), "Duplicate scene entity UUID");
    expectRejected(path, replace(validJson, "\"type\":\"kinetik.transform\"", "\"type\":\"unknown\""), "Unknown scene component");
    expectRejected(path, replace(validJson, "\"version\":1", "\"version\":2"), "component version");
    expectRejected(path, replace(validJson, "\"parent\":null}]", "\"parent\":null},{}]"), "duplicate scene component");
    const auto withMesh = replace(validJson, "\"parent\":null}]", "\"parent\":null}," + std::string{validMesh} + "]");
    const auto withFinish = replace(withMesh, validMesh, replace(validMesh, "}", R"(,"finish":"clay"})"));
    for (const auto* invalid : {"null", "1", "false", "{}", "\"Clay\"", "\"unknown\""}) {
        expectRejected(path, replace(withFinish, "\"clay\"", invalid), "Invalid mesh surface finish");
    }
    expectRejected(path, replace(withFinish, "\"clay\"", R"("clay","extra":1)"), "Invalid fields");
    expectRejected(path, replace(withMesh, assetId, "00000000-0000-0000-0000-000000000000"), "UUID must be nonzero");
    expectRejected(path, replace(withMesh, validMesh, replace(validMesh, "\"version\":1", "\"version\":2")),
                   "component version");
    expectRejected(path, replace(withMesh, validMesh, std::string{validMesh} + "," + std::string{validMesh}),
                   "duplicate scene component");
    expectRejected(path,
                   replace(R"({"schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef",
                            "entities":[{"id":"90000000-0000-0000-0000-000000000001","components":[null]}]})",
                           "null", validMesh),
                   "Mesh component requires a Transform");
    const auto withBox = replace(validJson, "\"parent\":null}]", "\"parent\":null}," + std::string{validBox} + "]");
    expectRejected(path, replace(withBox, "[1,2,3]", "[1,0,3]"), "finite, positive half extents");
    expectRejected(path, replace(withBox, "[1,2,3]", "[1,2]"), "vector length");
    expectRejected(path, replace(withBox, validBox, std::string{validBox} + "," + std::string{validBox}),
                   "duplicate scene component");
    const auto withName = replace(validJson, "\"parent\":null}]", "\"parent\":null}," + std::string{validName} + "]");
    expectRejected(path, replace(withName, validName, std::string{validName} + "," + std::string{validName}),
                   "duplicate scene component");
    expectRejected(path, replace(withName, "\"Барьер 地図 🧪\"", "null"), "Entity name must be a string");
    expectRejected(path, replace(withName, entityName, R"(first\u0000second)"), "Invalid entity name");
    expectRejected(path, replace(withName, entityName, std::string(kinetik::world::maxEntityNameBytes + 1, 'a')),
                   "Invalid entity name");
    expectRejected(path,
                   replace(R"({"schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef",
                            "entities":[{"id":"90000000-0000-0000-0000-000000000001","components":[null]}]})",
                           "null", validBox),
                   "Box collider requires a Transform");
    expectRejected(path, replace(validJson, "\"position\":[0,0,0]", "\"position\":[0,0]"), "vector length");
    expectRejected(path, replace(validJson, "\"position\":[0,0,0]", "\"position\":[1e40,0,0]"), "float range");
    expectRejected(path, replace(validJson, "\"rotation\":[0,0,0,1]", "\"rotation\":[0,0,0,2]"), "Invalid scene local transform");
    expectRejected(path, replace(validJson, "\"parent\":\"90000000-0000-0000-0000-000000000001\"",
                                 "\"parent\":\"90000000-0000-0000-0000-000000000002\""), "unknown parent UUID");
    expectRejected(path, replace(validJson, "\"parent\":null", "\"parent\":\"10000000-0000-0000-0000-000000000001\""),
                   "parent cycle");
    expectRejected(path, replace(validJson, "kinetik.transform", std::string(1, static_cast<char>(0xff))), "Invalid UTF-8 JSON");
    expectRejected(path, std::string{validJson} + '\0', "NUL byte");
    expectRejected(path, std::string(24, '[') + "0" + std::string(24, ']'), "depth limit");
    expectRejected(path, std::string(kinetik::serialization::maxSceneBytes + 1, ' '), "size is outside the limit");

    std::string tooManyEntities = R"({"schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef","entities":[{})";
    for (std::size_t i = 0; i < kinetik::serialization::maxSceneEntities; ++i) {
        tooManyEntities += ",{}";
    }
    tooManyEntities += "]}";
    expectRejected(path, tooManyEntities, "entity limit");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected the scene fixture directory");
    const auto directory = std::filesystem::path{argv[1]} / std::filesystem::path{u8"Сцена 地図 🧪"};
    std::filesystem::create_directories(directory);
    roundtrip(directory / std::filesystem::path{u8"Проверка мира.json"});
    lightingRoundtrip(directory / std::filesystem::path{u8"Освещение сцены.json"});
    finishRoundtrip(directory / std::filesystem::path{u8"Материал меша.json"});
    prefabRoundtrip(directory / std::filesystem::path{u8"Шаблон с мешем и коллизией.prefab.json"});
    nameComponent();
    rigidBodyInput(directory / "body.json");
    segmentInput(directory / std::filesystem::path{u8"Секции стены.json"});
    rejectsInvalidInput(directory / "invalid.json");
    std::cout << "Scene roundtrip, Unicode paths and input validation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
