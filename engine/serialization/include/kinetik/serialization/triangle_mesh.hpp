#pragma once

#include <array>
#include <cstddef>
#include <iosfwd>

namespace kinetik::serialization {

struct TriangleMesh {
    std::array<std::array<float, 3>, 3> positions{};
    std::array<std::array<float, 2>, 3> texcoords{};
};

inline constexpr std::size_t triangleMeshSizeBytes = 68;

// KMSH v3 stores three XYZ positions in metres, then three UV pairs with an upper-left origin.
// Operations borrow the binary stream and throw on malformed data or I/O failure.
[[nodiscard]] TriangleMesh readTriangleMesh(std::istream& input);
void writeTriangleMesh(std::ostream& output, const TriangleMesh& mesh);

} // namespace kinetik::serialization
