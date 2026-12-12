#include <kinetik/world/world.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using kinetik::core::Uuid;
using kinetik::world::AffineMatrix;
using kinetik::world::EntityHandle;
using kinetik::world::LocalTransform;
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

void expectMatrix(const AffineMatrix& actual, const AffineMatrix& expected, const char* message)
{
    for (std::size_t i = 0; i < actual.size(); ++i) {
        require(std::abs(actual[i] - expected[i]) <= 1e-6, message);
    }
}

Uuid uuid(unsigned char id)
{
    Uuid result{};
    result.back() = std::byte{id};
    return result;
}

EntityHandle createWithTransform(World& world, unsigned char id, const LocalTransform& local = {})
{
    const auto entity = world.create(uuid(id)).value();
    world.setLocalTransform(entity, local).value();
    return entity;
}

void localTransform()
{
    World world;
    const auto entity = world.create(uuid(1)).value();
    require(world.uuid(entity).value() == uuid(1), "Handle did not resolve its stable UUID");
    require(!world.localTransform(entity).value(), "Create attached an implicit transform");
    expectError(world.parent(entity), WorldError::missingTransform, "Entity without TRS reported a transform parent");
    expectError(world.worldMatrix(entity), WorldError::missingTransform, "Entity without TRS produced a matrix");
    world.setLocalTransform(entity, {}).value();
    expectMatrix(world.worldMatrix(entity).value(), {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    }, "Default local TRS did not produce identity");

    constexpr auto halfRootTwo = std::numbers::sqrt2_v<float> / 2.0f;
    const LocalTransform local{
        .position = {10, -2, 4},
        .rotation = {0, halfRootTwo, 0, halfRootTwo},
        .scale = {2, -3, 0},
    };
    world.setLocalTransform(entity, local).value();
    expectMatrix(world.worldMatrix(entity).value(), {
        0, 0, -2, 0,
        0, -3, 0, 0,
        0, 0, 0, 0,
        10, -2, 4, 1,
    }, "Local matrix did not follow the right-handed T*R*S convention");

    auto invalid = local;
    invalid.position[0] = std::numeric_limits<float>::infinity();
    expectError(world.setLocalTransform(entity, invalid), WorldError::invalidTransform, "Infinite position accepted");
    invalid = local;
    invalid.scale[0] = std::numeric_limits<float>::quiet_NaN();
    expectError(world.setLocalTransform(entity, invalid), WorldError::invalidTransform, "NaN scale accepted");
    invalid = local;
    invalid.rotation = {0, 0, 0, 0};
    expectError(world.setLocalTransform(entity, invalid), WorldError::invalidTransform, "Zero quaternion accepted");
    invalid.rotation = {0, 0, 0, 2};
    expectError(world.setLocalTransform(entity, invalid), WorldError::invalidTransform, "Nonunit quaternion accepted");
    invalid.rotation[3] = std::numeric_limits<float>::quiet_NaN();
    expectError(world.setLocalTransform(entity, invalid), WorldError::invalidTransform, "NaN quaternion accepted");
    require(world.localTransform(entity).value() == local, "Invalid TRS changed the stored transform");
}

void surfaceFinishOwnership()
{
    using kinetik::world::SurfaceFinish;
    World source;
    const auto first = createWithTransform(source, 1);
    const auto second = createWithTransform(source, 2);
    expectError(source.setSurfaceFinish(first, SurfaceFinish::chalk), WorldError::missingMesh,
                "Assigned a finish without a mesh");
    source.setSurfaceFinish(first, std::nullopt).value();
    source.setMeshAsset(first, uuid(3)).value();
    source.setMeshAsset(second, uuid(3)).value();
    source.setSurfaceFinish(first, SurfaceFinish::chalk).value();
    expectError(source.setSurfaceFinish(first, static_cast<SurfaceFinish>(42)), WorldError::invalidSurfaceFinish,
                "Assigned an unknown finish");
    require(source.surfaceFinish(first).value() == SurfaceFinish::chalk && !source.surfaceFinish(second).value(),
            "An invalid assignment or a shared mesh changed instance materials");
    source.forEach([&](const auto& entity, const auto&) {
        expectError(source.setSurfaceFinish(entity, std::nullopt), WorldError::readInProgress,
                    "Mutated a mesh finish during traversal");
    });
    source.setMeshAsset(first, uuid(4)).value();
    const auto clone = source.clone();
    const auto copy = clone->find(uuid(1)).value();
    require(clone->surfaceFinish(copy).value() == SurfaceFinish::chalk, "Asset replacement or cloning lost a finish");
    expectError(clone->surfaceFinish(first), WorldError::invalidEntity, "Read a foreign mesh finish");
    expectError(clone->setSurfaceFinish(first, std::nullopt), WorldError::invalidEntity, "Changed a foreign finish");
    clone->setSurfaceFinish(copy, std::nullopt).value();
    require(!clone->surfaceFinish(copy).value() && clone->meshAsset(copy).value() == uuid(4) &&
                source.surfaceFinish(first).value() == SurfaceFinish::chalk,
            "Clearing an override changed the mesh or its source world");
    source.setMeshAsset(first, std::nullopt).value();
    require(!source.surfaceFinish(first).value(), "Orphaned finish after mesh removal");
    source.setMeshAsset(first, uuid(4)).value();
    require(!source.surfaceFinish(first).value(), "Reattaching a mesh resurrected a discarded override");
}

void segmentOwnership()
{
    using namespace kinetik::world;
    World editor;
    const auto wall = createWithTransform(editor, 1);
    const auto part = createWithTransform(editor, 2);
    editor.setParent(part, wall).value();
    constexpr BoxHalfExtents box{1, 0.5f, 0.1f};
    constexpr DestructibleSegment strong{maxSegmentHealth, maxSegmentDebris};
    constexpr DestructibleSegment fragile{1, 0};
    expectError(editor.setDestructibleSegment(part, strong), WorldError::missingCollider, "Segment without a box");
    editor.setBoxCollider(part, box).value();
    editor.setDestructibleSegment(part, strong).value();
    expectError(editor.setBoxCollider(part, std::nullopt), WorldError::missingCollider, "Cleared segment collider");
    for (const auto invalid : {DestructibleSegment{0, 0}, DestructibleSegment{maxSegmentHealth + 1, 0},
                               DestructibleSegment{1, maxSegmentDebris + 1}}) {
        expectError(editor.setDestructibleSegment(part, invalid), WorldError::invalidDestructibleSegment,
                    "Invalid segment settings accepted");
    }
    editor.forEach([&](const auto&, const auto&) {
        expectError(editor.setDestructibleSegment(part, std::nullopt), WorldError::readInProgress,
                    "Segment changed during traversal");
    });
    require(editor.destructibleSegment(part).value() == strong && editor.boxCollider(part).value() == box,
            "Failed edits affected the segment or its collider");
    const auto runtime = editor.clone();
    const auto fragment = runtime->find(uuid(2)).value();
    require(runtime->destructibleSegment(fragment).value() == strong && runtime->parent(fragment).value() ==
                runtime->find(uuid(1)), "Cloning lost segment settings or hierarchy");
    runtime->setDestructibleSegment(fragment, fragile).value();
    require(runtime->destructibleSegment(fragment).value() == fragile &&
                editor.destructibleSegment(part).value() == strong, "Worlds shared a segment");
    editor.setParent(part, std::nullopt).value();
    editor.setRigidBody(part, RigidBody{}).value();
    editor.setRigidBody(part, std::nullopt).value();
    require(editor.destructibleSegment(part).value() == strong, "Implicit static body lost segment settings");
    for (const auto motion : {MotionType::dynamic, MotionType::kinematic}) {
        const RigidBody moving{motion};
        expectError(editor.setRigidBody(part, moving), WorldError::segmentRequiresStatic, "Moved a segment");
        editor.setDestructibleSegment(part, std::nullopt).value();
        editor.setRigidBody(part, moving).value();
        expectError(editor.setDestructibleSegment(part, strong), WorldError::segmentRequiresStatic,
                    "Segment accepted on a moving body");
        require(!editor.destructibleSegment(part).value() && editor.rigidBody(part).value() == moving,
                "Failed assignment modified a moving body");
        editor.setRigidBody(part, RigidBody{}).value();
        editor.setDestructibleSegment(part, strong).value();
    }
    editor.requestDestroy(part).value();
    require(editor.flush().value() == 1, "Segment was not removed");
    expectError(editor.destructibleSegment(part), WorldError::invalidEntity, "Stale handle read a segment");
    expectError(editor.setDestructibleSegment(part, strong), WorldError::invalidEntity, "Stale handle wrote a segment");
    require(!editor.destructibleSegment(createWithTransform(editor, 2)).value(), "Stale segment reused");
}

void rigidBodyOwnership()
{
    using namespace kinetik::world;
    World world;
    const auto entity = createWithTransform(world, 1);
    const auto parent = createWithTransform(world, 2);
    constexpr BoxHalfExtents box{1, 2, 3};
    constexpr RigidBody dynamic{MotionType::dynamic, 42.0f, 0.7f, 0.15f, true};
    expectError(world.setRigidBody(entity, dynamic), WorldError::missingCollider, "Body without a collider accepted");
    world.setBoxCollider(entity, box).value();
    require(!world.rigidBody(entity).value(), "Collider created an explicit body");
    world.setRigidBody(entity, dynamic).value();
    auto copy = world.rigidBody(entity).value().value();
    copy.massKg = 0.0f;
    const auto inf = std::numeric_limits<float>::infinity();
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto invalid : {copy, RigidBody{.motion = static_cast<MotionType>(99)},
                               RigidBody{.massKg = maxBodyMassKg + 1}, RigidBody{.massKg = nan},
                               RigidBody{.friction = -1}, RigidBody{.friction = maxBodyFriction + 1},
                               RigidBody{.friction = inf}, RigidBody{.restitution = -1},
                               RigidBody{.restitution = 1.01f}, RigidBody{.restitution = nan}}) {
        expectError(world.setRigidBody(entity, invalid), WorldError::invalidRigidBody, "Invalid body accepted");
        require(world.rigidBody(entity).value() == dynamic, "Invalid body changed existing settings");
    }
    expectError(world.setBoxCollider(entity, std::nullopt), WorldError::missingCollider, "Body lost its collider");
    expectError(world.setParent(entity, parent), WorldError::movingBodyRequiresRoot, "Moving child accepted");
    require(world.boxCollider(entity).value() == box && !world.parent(entity).value(), "Failed write changed entity");
    world.forEach([&](const auto&, const auto&) {
        expectError(world.setRigidBody(entity, std::nullopt), WorldError::readInProgress, "Body changed during read");
        require(world.rigidBody(entity).value() == dynamic, "Body lost during read");
    });
    constexpr RigidBody fixed{MotionType::staticBody, minBodyMassKg, 0.0f, 0.0f};
    constexpr RigidBody driven{MotionType::kinematic, maxBodyMassKg, maxBodyFriction, 1.0f};
    world.setRigidBody(entity, fixed).value();
    world.setParent(entity, parent).value();
    expectError(world.setRigidBody(entity, driven), WorldError::movingBodyRequiresRoot, "Kinematic child accepted");
    require(world.rigidBody(entity).value() == fixed, "Failed motion change replaced static settings");
    world.setParent(entity, std::nullopt).value();
    world.setRigidBody(entity, driven).value();
    world.setRigidBody(entity, std::nullopt).value();
    require(!world.rigidBody(entity).value() && world.boxCollider(entity).value() == box,
            "Removing body failed to preserve the collider");
    world.setRigidBody(entity, dynamic).value();
    world.requestDestroy(entity).value();
    require(world.flush().value() == 1, "Failed to release the body owner");
    const auto replacement = createWithTransform(world, 1);
    expectError(world.rigidBody(entity), WorldError::invalidEntity, "Stale handle read a body");
    expectError(world.setRigidBody(entity, fixed), WorldError::invalidEntity, "Stale handle wrote a body");
    require(!world.rigidBody(replacement).value(), "Replacement inherited stale body data");
}

void hierarchyAndDeferredDestruction()
{
    World world;
    const auto root = createWithTransform(world, 1, {.position = {10, 3, 2}, .scale = {2, 1, 1}});
    const LocalTransform childLocal{
        .position = {1, 2, 3},
        .rotation = {0, 0, std::sin(std::numbers::pi_v<float> / 8), std::cos(std::numbers::pi_v<float> / 8)},
    };
    const auto child = createWithTransform(world, 2, childLocal);
    const auto grandchild = createWithTransform(world, 3, {.position = {2, 0, 0}});
    world.setParent(child, root).value();
    world.setParent(grandchild, child).value();

    constexpr auto rootTwo = std::numbers::sqrt2;
    constexpr auto halfRootTwo = rootTwo / 2.0;
    expectMatrix(world.worldMatrix(grandchild).value(), {
        rootTwo, halfRootTwo, 0, 0,
        -rootTwo, halfRootTwo, 0, 0,
        0, 0, 1, 0,
        12 + 2 * rootTwo, 5 + rootTwo, 5, 1,
    }, "Composition lost ancestor translation, rotation, scale or shear");

    expectError(world.setParent(root, root), WorldError::parentCycle, "Self cycle accepted");
    expectError(world.setParent(root, grandchild), WorldError::parentCycle, "Ancestor cycle accepted");
    require(!world.parent(root).value() && world.parent(child).value() == root &&
            world.parent(grandchild).value() == child, "Rejected cycles changed hierarchy");

    auto updated = childLocal;
    updated.position[0] = 2;
    world.setLocalTransform(child, updated).value();
    require(world.parent(child).value() == root && world.worldMatrix(child).value()[12] == 14,
            "Replacing TRS lost the parent or failed to update the matrix");
    const auto beforeFlush = world.worldMatrix(grandchild).value();
    world.forEach([&](const EntityHandle&, const Uuid&) {
        expectError(world.setLocalTransform(child, {}), WorldError::readInProgress, "TRS changed during a read");
        expectError(world.setParent(child, std::nullopt), WorldError::readInProgress, "Link changed during a read");
        world.requestDestroy(root).value();
        require(world.parent(child).value() == root, "Queued parent destruction detached the child");
        require(world.worldMatrix(grandchild).value() == beforeFlush, "Queued destruction changed the matrix");
    });

    require(world.flush().value() == 1 && !world.isAlive(root), "Queued parent was not destroyed once");
    require(!world.parent(child).value() && world.parent(grandchild).value() == child,
            "Removing a parent did not detach only its direct child");
    require(world.localTransform(child).value() == updated, "Parent removal changed the child's local TRS");
    expectMatrix(world.worldMatrix(grandchild).value(), {
        halfRootTwo, halfRootTwo, 0, 0,
        -halfRootTwo, halfRootTwo, 0, 0,
        0, 0, 1, 0,
        2 + rootTwo, 2 + rootTwo, 3, 1,
    }, "Descendant retained influence from the deleted root");
    world.setParent(grandchild, std::nullopt).value();
    require(!world.parent(grandchild).value() && world.worldMatrix(grandchild).value()[12] == 2,
            "Explicit detach did not preserve local translation");
}

void invalidHandlesAndOverflow()
{
    World world;
    World other;
    const auto root = createWithTransform(world, 1);
    const auto child = createWithTransform(world, 2);
    const auto missing = world.create(uuid(3)).value();
    const auto stale = createWithTransform(world, 4);
    const auto foreign = createWithTransform(other, 1);
    world.requestDestroy(stale).value();
    require(world.flush().value() == 1, "Failed to destroy transform entity");
    const auto replacement = createWithTransform(world, 4);
    world.setParent(child, root).value();

    for (const auto& invalid : {EntityHandle{}, foreign, stale}) {
        expectError(world.uuid(invalid), WorldError::invalidEntity, "Invalid handle resolved UUID");
        expectError(world.localTransform(invalid), WorldError::invalidEntity, "Invalid handle read TRS");
        expectError(world.setLocalTransform(invalid, {}), WorldError::invalidEntity, "Invalid handle wrote TRS");
        expectError(world.parent(invalid), WorldError::invalidEntity, "Invalid child read hierarchy");
        expectError(world.setParent(invalid, root), WorldError::invalidEntity, "Invalid child entered hierarchy");
        expectError(world.setParent(child, invalid), WorldError::invalidEntity, "Invalid parent entered hierarchy");
        expectError(world.worldMatrix(invalid), WorldError::invalidEntity, "Invalid handle resolved a matrix");
    }
    expectError(world.setParent(missing, root), WorldError::missingTransform, "Child lacking TRS was linked");
    expectError(world.setParent(child, missing), WorldError::missingTransform, "Parent lacking TRS was linked");
    require(world.parent(child).value() == root && !world.parent(replacement).value() && !other.parent(foreign).value(),
            "Failed writes changed hierarchy");

    World oversized;
    constexpr auto largest = std::numeric_limits<float>::max();
    std::optional<EntityHandle> ancestor;
    for (unsigned char id = 1; id <= 9; ++id) {
        const auto entity = createWithTransform(oversized, id, {.scale = {largest, largest, largest}});
        oversized.setParent(entity, ancestor).value();
        ancestor = entity;
    }
    expectError(oversized.worldMatrix(*ancestor), WorldError::transformOverflow, "Overflowing matrix was returned");
}

} // namespace

int main()
{
    try {
        localTransform();
        surfaceFinishOwnership();
        rigidBodyOwnership();
        segmentOwnership();
        hierarchyAndDeferredDestruction();
        invalidHandlesAndOverflow();
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
