#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <limits>
#include <vector>

namespace kinetik::serialization {

struct MeshVertex {
    std::array<float, 3> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 3> normal{};
    std::array<float, 4> tangent{};
    bool operator==(const MeshVertex&) const = default;
};

inline constexpr std::uint32_t noMeshMaterial = std::numeric_limits<std::uint32_t>::max();
inline constexpr std::uint32_t maxMeshVertices = 1'000'000;
inline constexpr std::uint32_t maxMeshIndices = 6'000'000;
inline constexpr std::uint32_t maxMeshPrimitives = 65'536;
inline constexpr std::uint32_t meshVersion = 7;
inline constexpr std::size_t maxMeshFileBytes = 20 + 48 * maxMeshVertices + 4 * maxMeshIndices + 20 * maxMeshPrimitives;

struct MeshIndexRange {
    std::uint32_t firstIndex{};
    std::uint32_t indexCount{};
    bool operator==(const MeshIndexRange&) const = default;
};

struct MeshPrimitive {
    std::uint32_t firstIndex{};
    std::uint32_t indexCount{};
    std::uint32_t materialSlot{noMeshMaterial};
    std::array<std::uint32_t, 2> lodIndexCounts{};

    // Level zero is the original geometry. Clamp to the last available level.
    [[nodiscard]] constexpr MeshIndexRange range(std::size_t level) const noexcept
    {
        MeshIndexRange result{firstIndex, indexCount};
        for (std::size_t i = 0; i < level && i < lodIndexCounts.size() && lodIndexCounts[i]; ++i) {
            result = {result.firstIndex + result.indexCount, lodIndexCounts[i]};
        }
        return result;
    }
    bool operator==(const MeshPrimitive&) const = default;
};

struct Mesh {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<MeshPrimitive> primitives;
    [[nodiscard]] std::size_t triangleCount(std::size_t level = 0) const noexcept
    {
        std::size_t count = 0;
        for (const auto& primitive : primitives) {
            count += primitive.range(level).indexCount;
        }
        return count / 3;
    }
    bool operator==(const Mesh&) const = default;
};

// KMSH v7 stores indexed triangle lists. Positions are in metres, UVs use the
// upper-left origin, and normals are unit length. Primitive ranges cover the
// index list in order. Tangents are unit, orthogonal to the normal and carry
// handedness ±1 in w. Four zeroes mean there is no authored tangent basis.
// Each primitive's optional smaller levels immediately follow its original
// list and share its material slot in the model's material table.
// Throws std::runtime_error for malformed geometry, ranges or attributes.
void validateMesh(const Mesh& mesh);

// Both operations borrow a binary stream and throw on invalid data or I/O.
[[nodiscard]] Mesh readMesh(std::istream& input);
void writeMesh(std::ostream& output, const Mesh& mesh);

} // namespace kinetik::serialization
