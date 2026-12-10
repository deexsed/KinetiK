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
        hierarchyAndDeferredDestruction();
        invalidHandlesAndOverflow();
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
