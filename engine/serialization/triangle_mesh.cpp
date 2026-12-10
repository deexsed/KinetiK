#include <kinetik/serialization/triangle_mesh.hpp>

#include "little_endian.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <istream>
#include <limits>
#include <ostream>
#include <stdexcept>

namespace kinetik::serialization {
namespace {

constexpr std::array magic{std::byte{'K'}, std::byte{'M'}, std::byte{'S'}, std::byte{'H'}};
constexpr std::uint32_t version = 4;
constexpr auto vertexCount = TriangleMesh{}.positions.size();
constexpr auto componentCount = TriangleMesh{}.positions.front().size() + TriangleMesh{}.texcoords.front().size() +
                                TriangleMesh{}.normals.front().size();
using MeshBytes = std::array<std::byte, triangleMeshSizeBytes>;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(TriangleMesh{}.texcoords.size() == vertexCount);
static_assert(TriangleMesh{}.normals.size() == vertexCount);
static_assert(triangleMeshSizeBytes == magic.size() + 4 * (1 + vertexCount * componentCount));

void validateCoordinate(float value)
{
    if (!std::isfinite(value)) {
        throw std::runtime_error{"Non-finite triangle coordinate"};
    }
}

void validateNormals(const TriangleMesh& mesh)
{
    constexpr double squaredLengthTolerance = 0.0001;
    for (const auto& [x, y, z] : mesh.normals) {
        const double squaredLength = static_cast<double>(x) * x + static_cast<double>(y) * y +
                                     static_cast<double>(z) * z;
        if (std::abs(squaredLength - 1.0) > squaredLengthTolerance) {
            throw std::runtime_error{"Triangle normal must have unit length"};
        }
    }
}

} // namespace

TriangleMesh readTriangleMesh(std::istream& input)
{
    MeshBytes bytes{};
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        throw std::runtime_error{"Invalid compiled triangle size"};
    }
    if (!std::ranges::equal(std::span{bytes}.first<magic.size()>(), magic)) {
        throw std::runtime_error{"Invalid compiled triangle magic"};
    }
    auto remaining = std::span<const std::byte>{bytes}.subspan(magic.size());
    const auto take = [&remaining] {
        const auto value = detail::decodeU32(remaining.first<4>());
        remaining = remaining.subspan(4);
        return value;
    };
    if (take() != version) {
        throw std::runtime_error{"Unsupported compiled triangle version"};
    }

    TriangleMesh mesh;
    const auto readCoordinates = [&take](auto& attribute) {
        for (auto& vertex : attribute) {
            for (auto& coordinate : vertex) {
                coordinate = std::bit_cast<float>(take());
                validateCoordinate(coordinate);
            }
        }
    };
    readCoordinates(mesh.positions);
    readCoordinates(mesh.texcoords);
    readCoordinates(mesh.normals);
    validateNormals(mesh);
    return mesh;
}

void writeTriangleMesh(std::ostream& output, const TriangleMesh& mesh)
{
    MeshBytes bytes{};
    auto next = std::ranges::copy(magic, bytes.begin()).out;
    next = std::ranges::copy(detail::encodeU32(version), next).out;
    const auto writeCoordinates = [&next](const auto& attribute) {
        for (const auto& vertex : attribute) {
            for (const float coordinate : vertex) {
                validateCoordinate(coordinate);
                next = std::ranges::copy(detail::encodeU32(std::bit_cast<std::uint32_t>(coordinate)), next).out;
            }
        }
    };
    writeCoordinates(mesh.positions);
    writeCoordinates(mesh.texcoords);
    writeCoordinates(mesh.normals);
    validateNormals(mesh);
    if (!output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size())) {
        throw std::runtime_error{"Cannot write the compiled triangle mesh"};
    }
}

} // namespace kinetik::serialization
