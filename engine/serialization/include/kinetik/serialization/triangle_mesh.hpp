#pragma once

#include <array>
#include <cstddef>
#include <iosfwd>

namespace kinetik::serialization {

struct TriangleMesh {
    std::array<std::array<float, 3>, 3> positions{};
};

inline constexpr std::size_t triangleMeshSizeBytes = 44;

// KMSH v2 stores nine finite binary32 coordinates in XYZ order. Each
// operation borrows the binary stream and throws on malformed data or I/O failure.
[[nodiscard]] TriangleMesh readTriangleMesh(std::istream& input);
void writeTriangleMesh(std::ostream& output, const TriangleMesh& mesh);

} // namespace kinetik::serialization
