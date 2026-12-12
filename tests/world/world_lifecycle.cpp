#include <kinetik/world/world.hpp>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using kinetik::core::parseUuid;
using kinetik::core::Uuid;
using kinetik::world::EntityHandle;
using kinetik::world::World;
using kinetik::world::WorldError;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

template <class T>
void expectError(const std::expected<T, WorldError>& result, WorldError error, const char* message)
{
    require(!result && result.error() == error, message);
}

void independentWorlds(const Uuid& uuid)
{
    World first;
    World second;
    std::size_t visited = 0;
    first.forEach([&](const EntityHandle&, const Uuid&) { ++visited; });
    require(visited == 0, "Empty world visited an entity");

    expectError(first.create(Uuid{}), WorldError::invalidUuid, "Nil UUID accepted");
    require(!first.find(Uuid{}), "Nil UUID entered the index");
    const auto firstEntity = first.create(uuid).value();
    const auto secondEntity = second.create(uuid).value();
    require(firstEntity != secondEntity, "Independent worlds shared an entity handle");
    require(first.find(uuid) == firstEntity && second.find(uuid) == secondEntity, "UUID lookup selected the wrong world");
    expectError(first.create(uuid), WorldError::duplicateUuid, "Duplicate UUID accepted");
    require(first.find(uuid) == firstEntity, "Duplicate creation changed the UUID index");
    first.forEach([&](const EntityHandle& handle, const Uuid& id) {
        require(handle == firstEntity && id == uuid, "A rejected creation left a registry entry");
        ++visited;
    });
    require(visited == 1, "A rejected creation changed the number of entities");

    require(!first.isAlive(secondEntity) && !second.isAlive(firstEntity), "Foreign handle resolved");
    require(!first.isAlive(EntityHandle{}), "Default handle resolved");
    expectError(first.requestDestroy(secondEntity), WorldError::invalidEntity, "Foreign handle queued removal");
    expectError(first.requestDestroy(EntityHandle{}), WorldError::invalidEntity, "Default handle queued removal");
    require(first.flush().value() == 0 && second.isAlive(secondEntity), "Invalid handle changed a world");
}

void cloneLiveEntities(const Uuid& childId, const Uuid& rootId)
{
    using namespace kinetik::world;
    const auto plainId = parseUuid("1ae12139-1e18-4d66-abcf-d5b5b1ee2951");
    const auto meshId = parseUuid("caf2ead9-8e40-4861-968b-24f06c7a4fe2");
    const LocalTransform rootPose{.position = {3, 2, 1}, .scale = {2, 3, 4}};
    const LocalTransform childPose{.position = {1, 2, 3}, .rotation = {0, 1, 0, 0}};
    constexpr BoxHalfExtents box{1, 2, 3};
    constexpr RigidBody body{MotionType::dynamic, 25, 0.75f, 0.25f, true};
    World editor;
    require(!editor.clone()->find(rootId), "Cloning an empty World created an entity");
    const auto root = editor.create(rootId).value();
    const auto child = editor.create(childId).value();
    const auto plain = editor.create(plainId).value();
    editor.setLocalTransform(root, rootPose).value();
    editor.setBoxCollider(root, box).value();
    editor.setRigidBody(root, body).value();
    editor.setLocalTransform(child, childPose).value();
    editor.setParent(child, root).value();
    editor.setMeshAsset(child, meshId).value();
    editor.setEntityName(plain, "Метка без Transform").value();
    editor.requestDestroy(root).value();

    std::unique_ptr<World> simulation;
    editor.forEach([&](const EntityHandle& handle, const Uuid&) {
        if (handle == child) {
            simulation = editor.clone();
            require(editor.readInProgress() && !simulation->readInProgress(), "Clone shared its source's read scope");
            require(simulation->flush().value() == 0, "Clone inherited pending destruction or a read scope");
        }
    });
    require(simulation != nullptr, "Clone was not created during traversal");
    const auto moving = simulation->find(rootId).value();
    const auto visual = simulation->find(childId).value();
    const auto label = simulation->find(plainId).value();
    require(!editor.isAlive(moving) && !simulation->isAlive(root), "Clone shared handles with its source");
    require(simulation->parent(visual).value() == moving && simulation->localTransform(moving).value() == rootPose &&
                simulation->localTransform(visual).value() == childPose &&
                simulation->worldMatrix(visual).value() == editor.worldMatrix(child).value(),
            "Clone lost or misdirected a parent link");
    require(simulation->meshAsset(visual).value() == meshId && simulation->rigidBody(moving).value() == body &&
                simulation->boxCollider(moving).value() == box && !simulation->rigidBody(visual).value() &&
                !simulation->localTransform(label).value() && simulation->entityName(label).value() == "Метка без Transform",
            "Clone lost or introduced components");
    simulation->setLocalTransform(moving, {}).value();
    simulation->setEntityName(label, "Изменено").value();
    require(editor.localTransform(root).value() == rootPose && editor.entityName(plain).value() == "Метка без Transform",
            "Simulation modified its source");
    require(editor.flush().value() == 1 && !editor.parent(child).value() && simulation->parent(visual).value() == moving,
            "Clone consumed or shared the editor destruction queue");
    simulation->requestDestroy(moving).value();
    require(simulation->flush().value() == 1 && !simulation->parent(visual).value(),
            "Pending destruction flag leaked into clone");
}

void deferredDestruction(const Uuid& firstId, const Uuid& secondId)
{
    World world;
    const auto first = world.create(firstId).value();
    const auto second = world.create(secondId).value();
    std::size_t visited = 0;

    world.forEach([&](const EntityHandle& handle, const Uuid& uuid) {
        require(world.readInProgress(), "Active traversal was not reported");
        require(world.isAlive(handle) && world.find(uuid) == handle, "Reader could not resolve its entity");
        if (++visited == 1) {
            require(world.requestDestroy(first).has_value(), "Reader could not queue destruction");
            world.forEach([&](const EntityHandle& nestedHandle, const Uuid&) {
                require(world.readInProgress(), "Nested traversal was not reported");
                require(world.isAlive(nestedHandle), "Nested reader missed a pending removal");
                require(world.requestDestroy(second).has_value(), "Nested reader could not queue destruction");
            });
            require(world.readInProgress(), "Nested traversal ended the outer read scope");
        }
        expectError(world.create(uuid), WorldError::readInProgress, "Structural creation occurred during a read");
        expectError(world.flush(), WorldError::readInProgress, "Structural destruction occurred during a read");
        require(world.isAlive(first) && world.isAlive(second), "Queued destruction invalidated a live entity");
    });

    require(!world.readInProgress(), "Read scope persisted after traversal");
    require(visited == 2 && world.flush().value() == 2, "Deferred requests were lost or applied more than once");
    require(world.flush().value() == 0, "Successful flush did not clear the destruction queue");
    require(!world.isAlive(first) && !world.isAlive(second) && !world.find(firstId) && !world.find(secondId),
            "Destroyed entities remained reachable");
    expectError(world.requestDestroy(first), WorldError::invalidEntity, "Destroyed entity accepted another request");
}

void unwindingAndReuse(const Uuid& uuid)
{
    struct VisitorFailure {};
    World world;
    const auto initial = world.create(uuid).value();
    bool visitorThrew = false;
    try {
        world.forEach([&](const EntityHandle& handle, const Uuid&) {
            require(world.requestDestroy(handle).has_value(), "Destruction request failed before visitor exception");
            throw VisitorFailure{};
        });
    } catch (const VisitorFailure&) {
        visitorThrew = true;
    }
    require(visitorThrew && !world.readInProgress() && world.isAlive(initial) && world.flush().value() == 1,
            "Visitor exception left the read scope open or lost its request");

    // The pinned EnTT's 32-bit entity type wraps its native version within 4096 reuses.
    for (int iteration = 0; iteration < 4097; ++iteration) {
        const auto replacement = world.create(uuid).value();
        require(replacement != initial && world.find(uuid) == replacement && !world.isAlive(initial),
                "A stale handle resolved after slot reuse");
        require(world.requestDestroy(replacement).has_value() && world.flush().value() == 1,
                "Replacement entity could not be destroyed");
    }
}

void handlesOutliveWorld(const Uuid& uuid)
{
    std::optional<World> storage;
    const auto obsolete = storage.emplace().create(uuid).value();
    require(storage->requestDestroy(obsolete).has_value(), "Could not queue a request before World destruction");
    storage.reset();
    auto& replacement = storage.emplace();
    const auto live = replacement.create(uuid).value();
    require(obsolete != live && !replacement.isAlive(obsolete) && replacement.isAlive(live),
            "A handle survived destruction and replacement of its World");
    expectError(replacement.requestDestroy(obsolete), WorldError::invalidEntity, "Expired world handle queued removal");
    require(replacement.flush().value() == 0, "A pending request escaped its destroyed World");
}

} // namespace

int main() try
{
    const auto firstId = parseUuid("097ca355-dd20-4ad8-9ce2-860e566f3180");
    const auto secondId = parseUuid("c9fdaa9d-afa1-424c-82eb-3ffb8724f2cb");
    independentWorlds(firstId);
    cloneLiveEntities(firstId, secondId);
    deferredDestruction(firstId, secondId);
    unwindingAndReuse(firstId);
    handlesOutliveWorld(firstId);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
