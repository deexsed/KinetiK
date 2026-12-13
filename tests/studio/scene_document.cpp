#include "scene_document.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {

using kinetik::core::parseUuid;
using kinetik::core::Uuid;
using kinetik::studio::SceneDocument;
using kinetik::world::LocalTransform;

const auto sceneId = parseUuid("01234567-89ab-cdef-1234-567890abcdef");
const auto first = parseUuid("10000000-0000-0000-0000-000000000001");
const auto second = parseUuid("10000000-0000-0000-0000-000000000002");
const auto third = parseUuid("10000000-0000-0000-0000-000000000003");
const auto fourth = parseUuid("10000000-0000-0000-0000-000000000004");

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

template <class Action>
void rejects(Action action, std::string_view expected)
{
    try {
        action();
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(expected), error.what());
        return;
    }
    throw std::runtime_error{"Invalid document operation succeeded"};
}

std::optional<Uuid> parentOf(const kinetik::world::World& world, const Uuid& id)
{
    const auto parent = world.parent(world.find(id).value()).value();
    return parent ? std::optional{world.uuid(*parent).value()} : std::nullopt;
}

std::optional<Uuid> parentOf(const SceneDocument& document, const Uuid& id)
{
    return parentOf(document.world(), id);
}

void editingAndHistory()
{
    SceneDocument document{sceneId};
    require(document.id() == sceneId && !document.dirty() && !document.canUndo() && !document.canRedo(),
            "A new document does not start at a clean empty history");
    require(!document.undo() && !document.redo(), "Empty history replay reported an edit");
    rejects([&] { static_cast<void>(document.create(second, first)); }, "Unknown scene entity");
    require(!document.dirty() && !document.world().find(second), "A failed creation mutated the document");

    require(document.create(first) && document.create(second, first) && document.create(third, second),
            "Could not create a hierarchy");
    require(document.world().localTransform(document.world().find(first).value()).value() == LocalTransform{},
            "Creation did not add a default Transform");
    document.markSaved();
    rejects([&] { static_cast<void>(document.create(first)); }, "UUID already exists");
    rejects([&] { static_cast<void>(document.reparent(first, third)); }, "cycle");
    require(!document.reparent(second, first) && !document.dirty(), "No-op parenting made the document dirty");
    require(parentOf(document, first) == std::nullopt && parentOf(document, third) == second,
            "Failed parenting changed the hierarchy");

    LocalTransform changed;
    changed.position = {1.0f, -2.0f, 3.0f};
    changed.scale = {0.5f, 2.0f, 1.0f};
    auto invalid = changed;
    invalid.position.front() = std::numeric_limits<float>::infinity();
    rejects([&] { static_cast<void>(document.setLocalTransform(second, invalid)); }, "finite");
    require(!document.dirty(), "A failed Transform change made the document dirty");

    require(document.setLocalTransform(second, changed) && document.dirty(), "Transform edit did not start a new state");
    require(!document.setLocalTransform(second, changed), "No-op Transform edit added history");
    const auto oldHandle = document.world().find(second).value();
    require(document.erase(second) && !document.world().find(second) && !parentOf(document, third),
            "Deleting a parent did not detach its children");
    require(document.undo() && document.dirty() && parentOf(document, second) == first &&
                parentOf(document, third) == second,
            "Undo did not restore parent and child references by UUID");
    const auto restoredHandle = document.world().find(second).value();
    require(restoredHandle != oldHandle && !document.world().isAlive(oldHandle),
            "Undo reused a destroyed process-local handle");
    require(document.world().localTransform(restoredHandle).value() == changed,
            "Undo did not restore the deleted Transform");

    require(document.undo() && !document.dirty(), "Undo did not return to the saved state");
    require(document.redo() && document.dirty() && document.redo(), "Redo did not replay both changes");
    document.markSaved();
    require(document.undo() && document.dirty() && document.canRedo(), "Undo from a saved state lost its redo branch");
    require(document.create(fourth) && document.dirty() && !document.canRedo(),
            "New branch reused the saved marker of an erased state");
    require(document.reparent(third, fourth) && parentOf(document, third) == fourth,
            "Reparent did not retain the requested relationship");
    require(document.undo() && parentOf(document, third) == second && document.redo() &&
                parentOf(document, third) == fourth,
            "Reparent did not replay both relationships");
}

void lightingHistory()
{
    SceneDocument scene{sceneId};
    const auto original = scene.world().lighting();
    const kinetik::world::Lighting changed{128, 57, 8, 0.25f, -2};
    require(!scene.setLighting(original) && !scene.canUndo(), "Default lighting created an undo entry");
    require(scene.setLighting(changed) && scene.dirty() && scene.world().lighting() == changed,
            "Scene lighting edit did not reach the world");
    scene.markSaved();
    require(scene.undo() && scene.dirty() && scene.world().lighting() == original, "Lighting undo failed");
    auto invalid = changed;
    invalid.intensity = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)scene.setLighting(invalid); }, "lighting values out of bounds");
    require(scene.world().lighting() == original && scene.redo() && !scene.dirty() &&
                scene.world().lighting() == changed, "Invalid lighting mutated the world or redo history");
}

void finishHistory()
{
    using kinetik::world::SurfaceFinish;
    SceneDocument document{sceneId};
    const auto handle = [&] { return document.world().find(first).value(); };
    const auto finish = [&] { return document.world().surfaceFinish(handle()).value(); };
    require(document.create(first), "Could not create surface test entity");
    rejects([&] { static_cast<void>(document.setSurfaceFinish(first, SurfaceFinish::chalk)); }, "requires a mesh");
    require(document.setMeshAsset(first, second) && document.setSurfaceFinish(first, SurfaceFinish::chalk),
            "Could not set a mesh finish");
    document.markSaved();
    require(!document.setSurfaceFinish(first, SurfaceFinish::chalk) && !document.dirty(),
            "Applying the same finish changed the document");
    require(document.setMeshAsset(first, third) && finish() == SurfaceFinish::chalk &&
                document.setMeshAsset(first, std::nullopt) && !finish() && document.undo() &&
                document.world().meshAsset(handle()).value() == third && finish() == SurfaceFinish::chalk &&
                document.redo() && !finish() && document.undo() && document.undo() &&
                document.world().meshAsset(handle()).value() == second && finish() == SurfaceFinish::chalk &&
                !document.dirty(), "Mesh replacement or removal corrupted finish history");
    require(document.erase(first) && document.undo() && finish() == SurfaceFinish::chalk,
            "Undoing deletion lost the per-entity finish");
}

void bodyHistory()
{
    using namespace kinetik::world;
    SceneDocument document{sceneId};
    const RigidBody body{MotionType::dynamic, 10.0f, 0.375f, 0.625f, true};
    require(document.create(first), "Could not create body owner");
    rejects([&] { static_cast<void>(document.setRigidBody(first, body)); }, "requires a collider");
    require(document.setBoxCollider(first, BoxHalfExtents{1, 2, 3}) && document.setRigidBody(first, body),
            "Could not assign body to collider");
    const auto current = [&] { return document.world().rigidBody(document.world().find(first).value()).value(); };
    document.markSaved();
    require(!document.setRigidBody(first, body) && !document.dirty(), "Identical body edit created a command");
    require(document.setRigidBody(first, std::nullopt) && !current() && document.undo() && current() == body &&
                !document.dirty(), "Undo did not restore the saved body");
    rejects([&] { static_cast<void>(document.setBoxCollider(first, std::nullopt)); }, "requires a collider");
    require(!document.dirty() && document.redo() && !current() && document.undo() && current() == body,
            "Failed collider removal discarded the redo branch");
    require(document.erase(first) && document.undo() && current() == body, "Undelete lost body properties");
    const auto prefab = document.copyPrefab(first, fourth);
    require(document.create(second), "Could not create placement parent");
    document.markSaved();
    const std::array<Uuid, 1> child{third};
    rejects([&] { static_cast<void>(document.instantiatePrefab(prefab, child, second)); }, "root");
    require(!document.dirty() && !document.world().find(third), "Invalid moving child left a partial placement");
}

void segmentHistory()
{
    using namespace kinetik::world;
    SceneDocument document{sceneId};
    const DestructibleSegment original{50, 4};
    const DestructibleSegment changed{75, 0};
    require(document.create(first) && document.setBoxCollider(first, BoxHalfExtents{1, 2, 3}) &&
                document.setDestructibleSegment(first, original), "Failed to configure a static segment");
    const auto current = [&] {
        return document.world().destructibleSegment(document.world().find(first).value()).value();
    };
    document.markSaved();
    require(!document.setDestructibleSegment(first, original) && !document.dirty(),
            "Identical segment edit added history");
    require(document.setDestructibleSegment(first, changed) && document.undo() && current() == original &&
                !document.dirty(), "Undo did not restore the saved segment");
    rejects([&] { static_cast<void>(document.setBoxCollider(first, std::nullopt)); }, "requires a collider");
    rejects([&] { static_cast<void>(document.setRigidBody(first, RigidBody{MotionType::dynamic})); }, "static");
    require(!document.dirty() && document.redo() && current() == changed,
            "Rejected segment edits discarded redo or changed the save point");
    require(document.erase(first) && document.undo() && current() == changed,
            "Undo deletion did not restore the segment on its original UUID");
}

void loadedWithoutTransformAndReadScope()
{
    auto world = std::make_unique<kinetik::world::World>();
    require(world->create(first).has_value(), "Could not prepare an empty entity in a loaded scene");
    SceneDocument document{kinetik::serialization::LoadedScene{sceneId, std::move(world)}};
    require(!document.dirty(), "A loaded scene did not start clean");
    rejects([&] { static_cast<void>(document.create(second, first)); }, "parent requires a Transform");
    rejects([&] { static_cast<void>(document.setLocalTransform(first, {})); }, "requires a Transform");
    require(!document.world().find(second) && !document.canUndo(), "A failed edit added an entity or history");
    document.world().forEach([&](const auto&, const auto&) {
        rejects([&] { static_cast<void>(document.erase(first)); }, "traversal in progress");
    });
    require(document.world().find(first).has_value() && !document.canUndo(), "Removal failed after queuing an edit");
    require(document.erase(first) && document.undo(), "Could not undo deletion of an entity without a Transform");
    require(!document.world().localTransform(document.world().find(first).value()).value() && !document.dirty(),
            "Undo invented a Transform or lost the loaded save point");
}

void boundedHistory()
{
    SceneDocument document{sceneId};
    require(document.create(first), "Could not create an entity for history capacity checks");
    LocalTransform transform;
    transform.position[0] = 1.0f;
    require(document.setLocalTransform(first, transform), "Could not set the saved Transform");
    document.markSaved();

    for (int x = 2; x <= 257; ++x) {
        transform.position[0] = static_cast<float>(x);
        require(document.setLocalTransform(first, transform), "A bounded history edit failed");
    }
    for (int i = 0; i < 256; ++i) {
        require(document.undo(), "The retained history did not have all 256 commands");
    }
    require(!document.undo() && !document.dirty(), "History eviction lost the retained saved state");
    for (int i = 0; i < 256; ++i) {
        require(document.redo(), "The retained history did not replay all edits");
    }
    transform.position[0] = 258.0f;
    require(document.setLocalTransform(first, transform), "Could not evict the save point");
    while (document.undo()) {}
    require(document.dirty(), "Evicting a saved state made an unrelated state appear saved");
}

void prefabSubtreeAndPlacement()
{
    SceneDocument source{sceneId};
    const auto prefabId = parseUuid("01234567-89ab-cdef-1234-567890abcdee");
    require(source.create(first) && source.create(second, first) && source.create(third, second) &&
                source.create(fourth, third),
            "Could not prepare nested prefab source");
    LocalTransform changed;
    changed.position = {2.0f, -3.0f, 7.0f};
    changed.scale = {-1.0f, 2.0f, 0.25f};
    require(source.setLocalTransform(third, changed), "Could not edit the template Transform");
    source.markSaved();
    const auto prefab = source.copyPrefab(second, prefabId);
    require(prefab.id == prefabId && !prefab.world->find(first) && !parentOf(*prefab.world, second) &&
                parentOf(*prefab.world, third) == second && parentOf(*prefab.world, fourth) == third &&
                prefab.world->localTransform(prefab.world->find(third).value()).value() == changed,
            "Prefab did not preserve the subtree and detach its root");
    require(!source.dirty() && parentOf(source, second) == first, "Saving a prefab changed its source scene");

    SceneDocument target{sceneId};
    const std::array placed{
        parseUuid("20000000-0000-0000-0000-000000000003"),
        parseUuid("20000000-0000-0000-0000-000000000001"),
        parseUuid("20000000-0000-0000-0000-000000000002"),
    };
    require(target.create(first), "Could not create the destination parent");
    target.markSaved();
    require(target.instantiatePrefab(prefab, placed, first) == placed[0] && target.dirty() &&
                parentOf(target, placed[0]) == first && parentOf(target, placed[1]) == placed[0] &&
                parentOf(target, placed[2]) == placed[1] &&
                target.world().localTransform(target.world().find(placed[1]).value()).value() == changed,
            "Placement did not remap the hierarchy and preserve the local Transform");
    require(target.undo() && !target.dirty() && target.canRedo() && !target.world().find(placed[0]) &&
                !target.world().find(placed[1]) && !target.world().find(placed[2]),
            "Undo did not remove the entire placement");

    const std::array duplicateId{placed[0], placed[1], placed[1]};
    const std::array existingId{placed[0], placed[1], first};
    rejects([&] { static_cast<void>(target.instantiatePrefab(prefab, duplicateId)); }, "");
    rejects([&] { static_cast<void>(target.instantiatePrefab(prefab, existingId)); }, "");
    require(!target.dirty() && !target.world().find(placed[0]) && !target.world().find(placed[1]) &&
                target.world().find(first) && target.canRedo(),
            "Rejected placement left partial entities or discarded the redo branch");
    require(target.redo() && parentOf(target, placed[0]) == first && parentOf(target, placed[1]) == placed[0] &&
                parentOf(target, placed[2]) == placed[1],
            "Redo did not restore the same placed UUIDs");
}

} // namespace

int main() try
{
    editingAndHistory();
    lightingHistory();
    finishHistory();
    bodyHistory();
    segmentHistory();
    loadedWithoutTransformAndReadScope();
    boundedHistory();
    prefabSubtreeAndPlacement();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
