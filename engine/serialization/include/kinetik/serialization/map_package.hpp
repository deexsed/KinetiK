#pragma once

#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/serialization/mesh_material.hpp>
#include <kinetik/world/world.hpp>
#include <kinetik/world/surface_finish.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::serialization {

enum class MapTarget { client, server };

struct MapMesh {
    core::Uuid assetId;
    Revision contentHash;
    std::vector<MeshMaterial> materials; // Indexed by mesh material slot.

    bool operator==(const MapMesh&) const = default;
};

struct MapTexture {
    Revision contentHash;
    TextureRole role;

    auto operator<=>(const MapTexture&) const = default;
};

struct MapInstance {
    core::Uuid entityId;
    core::Uuid assetId;
    std::array<double, 16> worldFromModel; // Column-major affine matrix, positions in metres.
    std::optional<world::SurfaceFinish> finish = std::nullopt;

    bool operator==(const MapInstance&) const = default;
};

struct MapBody {
    core::Uuid entityId;
    world::MotionType motion;
    float massKg;
    bool continuous;
    std::uint32_t materialIndex;
    // Initial settings for a static segment. entityId is its stable fragment ID.
    std::optional<world::DestructibleSegment> segment = std::nullopt;

    bool operator==(const MapBody&) const = default;
};

struct MapPhysicsMaterial {
    float friction;
    float restitution;

    auto operator<=>(const MapPhysicsMaterial&) const = default;
};

struct MapPackage {
    MapTarget target;
    core::Uuid mapId;
    Revision revision;
    std::vector<core::Uuid> entityIds;
    Revision collisionRevision;
    std::vector<MapMesh> meshes;
    std::vector<MapInstance> instances;
    std::vector<MapTexture> textures;
    std::vector<MapBody> bodies;
    std::vector<MapPhysicsMaterial> physicsMaterials;
    world::Lighting lighting{}; // Client only. Server packets omit this field and require defaults here.

    bool operator==(const MapPackage&) const = default;
};

inline constexpr std::size_t maxMapEntities = 4096;
inline constexpr std::size_t maxMapTextures = 16'384;
inline constexpr std::size_t maxMapPackageBytes = 8 * 1024 * 1024;
inline constexpr std::size_t maxMapClientResourceBytes = 512 * 1024 * 1024;

// All operations are synchronous and borrow their inputs for the call.
// Package inputs use unique ascending entity UUIDs, ascending mesh asset UUIDs,
// and ascending instance entity UUIDs. Textures are unique and ordered by
// digest, then role. Every texture is referenced by a material slot with the
// same role. The texture digest names the associated compiled file.
// Both targets carry the same collision revision, one body per KCOL shape in
// ascending entity UUID order, and unique physics materials ordered by friction
// then restitution. Only client packets carry mesh resources, render instances,
// visual materials and textures.
// Invalid input and I/O failures throw std::runtime_error.
[[nodiscard]] Revision mapContentHash(std::span<const std::byte> bytes) noexcept;
// Replaces both physics tables together on success. Populate entityIds first.
// Reads the World on its owning thread. A bare collider uses default static settings.
void setMapPhysics(MapPackage& package, const world::World& source);
// Resolves the physics material and returns validated settings by value.
[[nodiscard]] world::RigidBody mapRigidBody(const MapPackage& package, const MapBody& body);
// Both targets must describe the same map and entity IDs. Existing values of
// their common revision are ignored. Assign the result to each target before encoding.
[[nodiscard]] Revision computeMapRevision(const MapPackage& client, const MapPackage& server);
[[nodiscard]] std::vector<std::byte> encodeMapPackage(const MapPackage& package);
[[nodiscard]] MapPackage decodeMapPackage(std::span<const std::byte> bytes);
[[nodiscard]] MapPackage readMapPackage(const std::filesystem::path& path);
// Confirms that separately decoded KMAP and KCOL inputs belong together.
void validateMapCollision(const MapPackage& manifest, const CollisionAsset& collision);
// Reads collision.kcol from the package directory. Checks identity, revision
// and ownership against a validated manifest before returning any boxes.
[[nodiscard]] CollisionAsset readMapCollision(const std::filesystem::path& directory, const MapPackage& manifest);

} // namespace kinetik::serialization
