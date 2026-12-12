#include <kinetik/physics/jolt_runtime.hpp>
#include <Jolt/Jolt.h>
#include "../physics/fixture/static_box.hpp"

#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using kinetik::core::parseUuid;
using namespace kinetik::serialization;

constexpr std::string_view mapId = "097ca355-dd20-4ad8-9ce2-860e566f3180";
constexpr std::string_view barrierId = "c9fdaa9d-afa1-424c-82eb-3ffb8724f2cb";
constexpr std::string_view floorId = "277975b8-2cf0-42d9-bc90-e1cca9607b25";

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

void expectInvalid(std::span<const std::byte> data, std::string_view diagnostic)
{
    try {
        static_cast<void>(decodeCollisionAsset(data));
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(diagnostic), error.what());
        std::cout << "rejected: " << error.what() << '\n';
        return;
    }
    throw std::runtime_error{"Malformed collision data was accepted"};
}

void checkCodec()
{
    const auto id = parseUuid(mapId);
    require(kinetik::core::uuidString(id) == mapId, "UUID roundtrip changed its canonical text");
    const auto empty = encodeCollisionAsset(id, {});
    const auto emptyMap = decodeCollisionAsset(empty.bytes);
    require(emptyMap.mapId == id && emptyMap.revision == empty.revision && emptyMap.boxes.empty(),
            "Collision roundtrip lost an empty static world");
    const StaticBox a{parseUuid(barrierId), {1, 2, 3}, {1, 1, 1}, {0, 0, 0, 1}};
    const StaticBox b{parseUuid(floorId), {2, 3, 4}, {1, 2, 3}, {0.6f, 0.8f, 0, 0}};
    const auto encoded = encodeCollisionAsset(id, std::array{a, b});
    const auto reversed = encodeCollisionAsset(id, std::array{b, a});
    require(encoded.revision == reversed.revision && encoded.bytes == reversed.bytes, "Box order changed the revision");
    const auto decoded = decodeCollisionAsset(encoded.bytes);
    require(decoded.revision == encoded.revision && decoded.mapId == id && decoded.boxes == std::vector{b, a},
            "Portable collision roundtrip lost entity data");

    auto unsupported = encoded.bytes;
    unsupported[4] = std::byte{2};
    expectInvalid(unsupported, "version");
    auto corrupted = encoded.bytes;
    corrupted.back() ^= std::byte{1};
    expectInvalid(corrupted, "integrity");
    expectInvalid(std::span{encoded.bytes}.first(12), "header");
    expectInvalid(std::span{encoded.bytes}.first(encoded.bytes.size() - 1), "integrity");
    corrupted = encoded.bytes;
    corrupted.push_back(std::byte{0});
    expectInvalid(corrupted, "integrity");
}

void checkPhysics(const CollisionAsset& asset)
{
    require(asset.mapId == parseUuid(mapId) && asset.boxes.size() == 2,
            "The artifact is not the reference barrier map");
    const kinetik::physics::JoltRuntime runtime;
    constexpr JPH::ObjectLayer staticLayer = 0;
    JPH::BroadPhaseLayerInterfaceTable layers{1, 1};
    layers.MapObjectToBroadPhaseLayer(staticLayer, JPH::BroadPhaseLayer{0});
    JPH::ObjectLayerPairFilterTable pairs{1};
    JPH::ObjectVsBroadPhaseLayerFilterTable broadPhaseFilter{layers, 1, pairs, 1};
    JPH::PhysicsSystem physics;
    physics.Init(16, 0, 16, 16, layers, broadPhaseFilter, pairs);
    JPH::BodyID barrier;
    JPH::BodyID floor;
    const auto barrierUuid = parseUuid(barrierId);
    const auto floorUuid = parseUuid(floorId);
    for (const auto& box : asset.boxes) {
        const auto body = kinetik::test::addStaticBox(physics.GetBodyInterface(), box, staticLayer);
        if (box.id == barrierUuid) {
            barrier = body;
        } else if (box.id == floorUuid) {
            floor = body;
        }
    }
    require(!barrier.IsInvalid() && !floor.IsInvalid(), "Reference entity IDs were not preserved");

    constexpr float tolerance = 0.00001f;
    const auto& query = physics.GetNarrowPhaseQuery();
    const auto expectHit = [&](const JPH::RRayCast& ray, JPH::BodyID body, float fraction, std::string_view label) {
        JPH::RayCastResult result;
        require(query.CastRay(ray, result) && result.mBodyID == body && std::abs(result.mFraction - fraction) <= tolerance,
                label);
        const auto point = ray.GetPointOnRay(result.mFraction);
        std::cout << label << " hit_fraction=" << result.mFraction
                  << " point_m=" << point.GetX() << ',' << point.GetY() << ',' << point.GetZ() << '\n';
    };
    expectHit(JPH::RRayCast{{0, 1, 0}, {8, 0, 0}}, barrier, 0.5f, "barrier-forward");
    expectHit(JPH::RRayCast{{8, 1, 0}, {-8, 0, 0}}, barrier, 0.375f, "barrier-reverse");
    expectHit(JPH::RRayCast{{0, 2, 0}, {0, -4, 0}}, floor, 0.5f, "floor-down");
    JPH::RayCastResult miss;
    require(!query.CastRay(JPH::RRayCast{{0, 3, 0}, {8, 0, 0}}, miss), "Ray above barrier hit a collider");
    std::cout << "barrier-above miss\n";
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
#else
int main(int argc, char* argv[])
#endif
{
    try {
        if (argc != 2 && argc != 3) {
            throw std::runtime_error{"Usage: kinetik-collision-check <artifact.kcol> [revision]"};
        }
        const std::filesystem::path artifact{argv[1]};
        if (argc == 2 && artifact == "--self-test") {
            checkCodec();
            return EXIT_SUCCESS;
        }
        const auto asset = readCollisionAsset(artifact);
        const auto revision = revisionHex(asset.revision);
        require(argc != 3 || revision == std::filesystem::path{argv[2]}.string(), "Unexpected collision revision");
        checkPhysics(asset);
        std::cout << "revision=" << revision << '\n';
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "Collision check: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
