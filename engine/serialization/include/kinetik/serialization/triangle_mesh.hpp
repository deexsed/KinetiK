#pragma once

#include <array>
#include <cstddef>
#include <iosfwd>

namespace kinetik::serialization {

struct TriangleMesh {
    std::array<std::array<float, 3>, 3> positions{};
    std::array<std::array<float, 2>, 3> texcoords{};
    std::array<std::array<float, 3>, 3> normals{};
};

inline constexpr std::size_t triangleMeshSizeBytes = 104;

// KMSH v4 stores three XYZ positions in metres, three UV pairs with an upper-left origin,
// and three unit XYZ normals in mesh space. All attributes use the same vertex order.
// Operations borrow the binary stream and throw on malformed data or I/O failure.
[[nodiscard]] TriangleMesh readTriangleMesh(std::istream& input);
void writeTriangleMesh(std::ostream& output, const TriangleMesh& mesh);

} // namespace kinetik::serialization
