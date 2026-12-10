#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kinetik::serialization {

using Uuid = std::array<std::byte, 16>;
using Revision = std::array<std::byte, 32>;

// Metres in a right-handed world, Y up. Rotation is a unit quaternion XYZW.
struct StaticBox {
    Uuid id;
    std::array<float, 3> center;
    std::array<float, 3> halfExtents;
    std::array<float, 4> rotation;

    bool operator==(const StaticBox&) const = default;
};

struct CollisionAsset {
    Uuid mapId;
    Revision revision;
    std::vector<StaticBox> boxes;
};

struct EncodedCollision {
    Revision revision;
    std::vector<std::byte> bytes;
};

inline constexpr std::size_t maxCollisionBoxes = 4096;

// All operations are synchronous. Invalid input or I/O errors throw std::runtime_error.
[[nodiscard]] Uuid parseUuid(std::string_view text);
[[nodiscard]] std::string uuidString(const Uuid& uuid);
[[nodiscard]] std::string revisionHex(const Revision& revision);
void validateStaticBox(const StaticBox& box);
[[nodiscard]] EncodedCollision encodeCollisionAsset(const Uuid& mapId, std::span<const StaticBox> boxes);
[[nodiscard]] CollisionAsset decodeCollisionAsset(std::span<const std::byte> bytes);
[[nodiscard]] CollisionAsset readCollisionAsset(const std::filesystem::path& path);

} // namespace kinetik::serialization
