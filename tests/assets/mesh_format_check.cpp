#include <kinetik/serialization/mesh.hpp>

#include <cstdlib>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace kinetik::serialization;

const Mesh quad{
    {{.position = {0.0f, 0.0f, 0.0f}, .texcoord = {0.0f, 1.0f}, .normal = {0.0f, 0.0f, 1.0f},
      .tangent = {1.0f, 0.0f, 0.0f, -1.0f}},
     {.position = {1.0f, 0.0f, 0.0f}, .texcoord = {1.0f, 1.0f}, .normal = {0.0f, 0.0f, 1.0f}},
     {.position = {1.0f, 1.0f, 0.0f}, .texcoord = {1.0f, 0.0f}, .normal = {0.0f, 0.0f, 1.0f}},
     {.position = {0.0f, 1.0f, 0.0f}, .texcoord = {0.0f, 0.0f}, .normal = {0.0f, 0.0f, 1.0f}}},
    {0, 1, 2, 0, 2, 3},
    {{0, 3, 42}, {3, 3, noMeshMaterial}},
};

constexpr char goldenBytes[] =
    "KMSH\x07\x00\x00\x00\x04\x00\x00\x00\x06\x00\x00\x00\x02\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f"
    "\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\xbf"
    "\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x80\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x01\x00\x00\x00\x02\x00\x00\x00\x00\x00\x00\x00\x02\x00\x00\x00\x03\x00\x00\x00"
    "\x00\x00\x00\x00\x03\x00\x00\x00\x2a\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x03\x00\x00\x00\x03\x00\x00\x00\xff\xff\xff\xff\x00\x00\x00\x00\x00\x00\x00\x00";
constexpr std::string_view golden{goldenBytes, sizeof(goldenBytes) - 1};
constexpr std::size_t verticesOffset = 20;
constexpr std::size_t indicesOffset = verticesOffset + 4 * 48;
constexpr std::size_t primitivesOffset = indicesOffset + 6 * 4;
static_assert(golden.size() == primitivesOffset + 2 * 20);

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

template <class Operation>
void expectError(Operation operation, std::string_view diagnostic)
{
    try {
        operation();
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(diagnostic), error.what());
        return;
    }
    throw std::runtime_error{"Malformed mesh data was accepted"};
}

void expectUnreadable(std::string_view bytes, std::string_view diagnostic)
{
    std::istringstream input{std::string{bytes}};
    expectError([&input] { static_cast<void>(readMesh(input)); }, diagnostic);
}

void expectBadField(std::size_t offset, const char (&field)[5], std::string_view diagnostic)
{
    std::string bytes{golden};
    bytes.replace(offset, 4, field, 4);
    expectUnreadable(bytes, diagnostic);
}

void expectUnwritable(const Mesh& invalid, std::string_view diagnostic)
{
    std::ostringstream output;
    expectError([&] { writeMesh(output, invalid); }, diagnostic);
    require(output.view().empty(), "Invalid mesh produced partial bytes");
}

} // namespace

int main() try
{
    std::ostringstream output;
    writeMesh(output, quad);
    require(output.view() == golden, "Encoded mesh bytes differ from the KMSH v7 contract");
    std::istringstream input{std::string{golden}};
    require(readMesh(input) == quad, "KMSH v7 decoded a different mesh");

    Mesh wideIndexMesh{{}, {0, 1, 65'536}, {{0, 3}}};
    wideIndexMesh.vertices.resize(65'537, quad.vertices[0]);
    wideIndexMesh.vertices[1] = quad.vertices[1];
    wideIndexMesh.vertices[65'536] = quad.vertices[2];
    std::stringstream wideIndexBytes;
    writeMesh(wideIndexBytes, wideIndexMesh);
    require(readMesh(wideIndexBytes) == wideIndexMesh, "KMSH v7 lost an index above the uint16 range");

    expectBadField(0, "XMSH", "magic");
    expectBadField(4, "\x06\x00\x00\x00", "version");
    expectBadField(8, "\x00\x00\x00\x00", "counts");
    expectBadField(8, "\xff\xff\xff\xff", "counts");
    expectBadField(12, "\x04\x00\x00\x00", "counts");
    expectBadField(12, "\xfc\xff\xff\xff", "counts");
    expectBadField(16, "\x03\x00\x00\x00", "counts");
    expectBadField(16, "\xff\xff\xff\xff", "counts");
    for (std::size_t length = 0; length < golden.size(); ++length) {
        expectUnreadable(golden.substr(0, length), "size");
    }
    expectUnreadable(std::string{golden} + '\0', "size");
    expectBadField(verticesOffset, "\x00\x00\xc0\x7f", "Non-finite");
    expectBadField(verticesOffset + 12, "\x00\x00\xc0\x7f", "Non-finite");
    expectBadField(verticesOffset + 20, "\x00\x00\xc0\x7f", "Non-finite");
    expectBadField(verticesOffset + 28, "\x00\x00\x00\x00", "unit length");
    expectBadField(verticesOffset + 40, "\x00\x00\x80\x3f", "orthonormal");
    expectBadField(verticesOffset + 44, "\x00\x00\x00\x00", "must be zero");
    expectBadField(indicesOffset, "\x04\x00\x00\x00", "index out of bounds");
    expectBadField(primitivesOffset + 4, "\x02\x00\x00\x00", "primitive range");
    expectBadField(primitivesOffset + 4, "\xff\xff\xff\xff", "primitive range");
    expectBadField(primitivesOffset + 12, "\x03\x00\x00\x00", "LOD range");
    expectBadField(primitivesOffset + 16, "\x03\x00\x00\x00", "LOD range");
    expectBadField(primitivesOffset + 20, "\x00\x00\x00\x00", "primitive range");
    expectBadField(primitivesOffset + 20, "\x06\x00\x00\x00", "primitive range");

    auto invalid = quad;
    invalid.vertices[2].position[2] = std::numeric_limits<float>::infinity();
    expectUnwritable(invalid, "Non-finite");
    invalid = quad;
    invalid.vertices[2].texcoord[1] = std::numeric_limits<float>::infinity();
    expectUnwritable(invalid, "Non-finite");
    invalid = quad;
    invalid.vertices[1].normal[1] = std::numeric_limits<float>::infinity();
    expectUnwritable(invalid, "Non-finite");
    invalid = quad;
    invalid.vertices[0].normal[2] = 2.0f;
    expectUnwritable(invalid, "unit length");
    invalid = quad;
    invalid.indices[5] = 4;
    expectUnwritable(invalid, "index out of bounds");
    invalid = quad;
    invalid.primitives.pop_back();
    expectUnwritable(invalid, "cover all indices");
    expectUnwritable({}, "counts");

    auto lod = quad;
    lod.primitives = {{0, 6, 42, {3, 0}}};
    lod.indices.insert(lod.indices.end(), {0, 1, 2});
    std::stringstream bytes;
    writeMesh(bytes, lod);
    require(readMesh(bytes) == lod, "LOD round trip lost ranges or indices");
    require(lod.triangleCount() == 2 && lod.triangleCount(1) == 1 && lod.triangleCount(2) == 1 &&
            lod.primitives.front().range(2) == MeshIndexRange{6, 3}, "Wrong fallback for missing LOD");
    lod.primitives.front().lodIndexCounts = {2, 0};
    expectUnwritable(lod, "LOD range");
    lod.primitives.front().lodIndexCounts = {0, 3};
    expectUnwritable(lod, "LOD range");
    lod.primitives.front().lodIndexCounts = {3, 0};
    lod.indices[5] = 1;
    lod.indices[8] = 3;
    expectUnwritable(lod, "outside the base primitive");
    lod.indices.resize(6);
    expectUnwritable(lod, "LOD range");

    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
