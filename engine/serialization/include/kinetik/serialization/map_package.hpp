#pragma once

#include <kinetik/serialization/collision_asset.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::serialization {

enum class MapTarget { client, server };

struct MapMesh {
    core::Uuid assetId;
    Revision contentHash;
    std::vector<std::array<float, 4>> materialColors; // Linear RGBA by mesh material slot.

    bool operator==(const MapMesh&) const = default;
};

struct MapInstance {
    core::Uuid entityId;
    core::Uuid assetId;
    std::array<double, 16> worldFromModel; // Column-major affine matrix, positions in metres.

    bool operator==(const MapInstance&) const = default;
};

struct MapPackage {
    MapTarget target;
    core::Uuid mapId;
    Revision revision;
    std::vector<core::Uuid> entityIds;
    std::optional<Revision> collisionRevision;
    std::vector<MapMesh> meshes;
    std::vector<MapInstance> instances;

    bool operator==(const MapPackage&) const = default;
};

inline constexpr std::size_t maxMapEntities = 4096;
inline constexpr std::size_t maxMapPackageBytes = 8 * 1024 * 1024;

// All operations are synchronous and borrow their inputs for the call.
// Package inputs use unique ascending entity UUIDs, ascending mesh asset UUIDs,
// and ascending instance entity UUIDs. Only server packets carry a collision
// revision. Only client packets carry mesh resources and render instances.
// Invalid input and I/O failures throw std::runtime_error.
[[nodiscard]] Revision mapContentHash(std::span<const std::byte> bytes) noexcept;
// Both targets must describe the same map and entity IDs. Existing values of
// their common revision are ignored. Assign the result to each target before encoding.
[[nodiscard]] Revision computeMapRevision(const MapPackage& client, const MapPackage& server);
[[nodiscard]] std::vector<std::byte> encodeMapPackage(const MapPackage& package);
[[nodiscard]] MapPackage decodeMapPackage(std::span<const std::byte> bytes);
[[nodiscard]] MapPackage readMapPackage(const std::filesystem::path& path);

} // namespace kinetik::serialization
