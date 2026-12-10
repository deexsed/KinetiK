#include <kinetik/serialization/triangle_mesh.hpp>

#include <cstdlib>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace kinetik::serialization;

constexpr TriangleMesh triangle{.positions = {{{1.0f, -2.0f, 0.5f},
                                               {0.0f, -0.5f, 4.0f},
                                               {2.0f, 3.0f, -4.0f}}},
                                .texcoords = {{{0.0f, 0.0f}, {1.0f, 0.25f}, {-0.5f, 2.0f}}},
                                .normals = {{{1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}}};
constexpr char goldenBytes[] = "KMSH\x04\x00\x00\x00"
    "\x00\x00\x80\x3f\x00\x00\x00\xc0\x00\x00\x00\x3f"
    "\x00\x00\x00\x00\x00\x00\x00\xbf\x00\x00\x80\x40"
    "\x00\x00\x00\x40\x00\x00\x40\x40\x00\x00\x80\xc0"
    "\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x80\x3f\x00\x00\x80\x3e"
    "\x00\x00\x00\xbf\x00\x00\x00\x40"
    "\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x80\xbf\x00\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x3f";
constexpr std::string_view golden{goldenBytes, sizeof(goldenBytes) - 1};
static_assert(golden.size() == triangleMeshSizeBytes);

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
    throw std::runtime_error{"Malformed triangle data was accepted"};
}

void expectUnreadable(std::string bytes, std::string_view diagnostic)
{
    std::istringstream input{std::move(bytes)};
    expectError([&input] { static_cast<void>(readTriangleMesh(input)); }, diagnostic);
}

} // namespace

int main() try
{
    std::ostringstream output;
    writeTriangleMesh(output, triangle);
    require(output.str() == golden, "Encoded mesh bytes differ from the KMSH v4 contract");
    std::istringstream input{std::string{golden}};
    const auto decoded = readTriangleMesh(input);
    require(decoded.positions == triangle.positions, "KMSH v4 decoded different positions");
    require(decoded.texcoords == triangle.texcoords, "KMSH v4 decoded different texture coordinates");
    require(decoded.normals == triangle.normals, "KMSH v4 decoded different normals");

    auto bad = std::string{golden};
    bad.front() = 'X';
    expectUnreadable(std::move(bad), "magic");
    bad = golden;
    bad[4] = '\x03';
    expectUnreadable(std::move(bad), "version");
    expectUnreadable(std::string{golden.substr(0, golden.size() - 1)}, "size");
    expectUnreadable(std::string{golden} + '\0', "size");
    bad = golden;
    bad.replace(8, 4, "\x00\x00\xc0\x7f", 4);
    expectUnreadable(std::move(bad), "Non-finite");
    bad = golden;
    bad.replace(44, 4, "\x00\x00\xc0\x7f", 4);
    expectUnreadable(std::move(bad), "Non-finite");
    bad = golden;
    bad.replace(68, 4, "\x00\x00\xc0\x7f", 4);
    expectUnreadable(std::move(bad), "Non-finite");
    bad = golden;
    bad.replace(68, 4, "\x00\x00\x00\x00", 4);
    expectUnreadable(std::move(bad), "unit length");

    auto nonFinite = triangle;
    nonFinite.positions[2][2] = std::numeric_limits<float>::infinity();
    std::ostringstream rejectedOutput;
    expectError([&] { writeTriangleMesh(rejectedOutput, nonFinite); }, "Non-finite");
    require(rejectedOutput.view().empty(), "Invalid mesh produced partial bytes");
    nonFinite = triangle;
    nonFinite.texcoords[2][1] = std::numeric_limits<float>::infinity();
    expectError([&] { writeTriangleMesh(rejectedOutput, nonFinite); }, "Non-finite");
    require(rejectedOutput.view().empty(), "Invalid texture coordinates produced partial bytes");
    nonFinite = triangle;
    nonFinite.normals[1][1] = std::numeric_limits<float>::infinity();
    expectError([&] { writeTriangleMesh(rejectedOutput, nonFinite); }, "Non-finite");
    require(rejectedOutput.view().empty(), "Non-finite normal produced partial bytes");
    auto nonUnit = triangle;
    nonUnit.normals[0][0] = 2.0f;
    expectError([&] { writeTriangleMesh(rejectedOutput, nonUnit); }, "unit length");
    require(rejectedOutput.view().empty(), "Non-unit normal produced partial bytes");

    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
