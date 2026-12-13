#pragma once

#include <kinetik/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace kinetik::serialization {

using Revision = std::array<std::byte, 32>;

// Metres in a right-handed world, Y up. Rotation is a unit quaternion XYZW.
struct StaticBox {
    core::Uuid id;
    std::array<float, 3> center;
    std::array<float, 3> halfExtents;
    std::array<float, 4> rotation;

    bool operator==(const StaticBox&) const = default;
};

struct CollisionAsset {
    core::Uuid mapId;
    Revision revision;
    std::vector<StaticBox> boxes;
};

struct EncodedCollision {
    Revision revision;
    std::vector<std::byte> bytes;
};

inline constexpr std::size_t maxCollisionBoxes = 4096;
inline constexpr std::size_t maxCollisionFileBytes = 60 + 56 * maxCollisionBoxes;

// All operations are synchronous. Invalid input or I/O errors throw std::runtime_error.
[[nodiscard]] std::string revisionHex(const Revision& revision);
void validateStaticBox(const StaticBox& box);
[[nodiscard]] EncodedCollision encodeCollisionAsset(const core::Uuid& mapId, std::span<const StaticBox> boxes);
[[nodiscard]] CollisionAsset decodeCollisionAsset(std::span<const std::byte> bytes);
[[nodiscard]] CollisionAsset readCollisionAsset(const std::filesystem::path& path);

} // namespace kinetik::serialization
