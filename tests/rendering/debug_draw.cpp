#include <kinetik/rendering/debug_draw.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace {

using kinetik::rendering::DebugDraw;
using kinetik::rendering::maxDebugVertices;
using Position = std::array<float, 3>;

constexpr Position lower{-1.0f, -2.0f, -3.0f};
constexpr Position upper{4.0f, 5.0f, 6.0f};
constexpr std::array color{0.0f, 0.2f, 0.4f, 1.0f};

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void checkLine()
{
    DebugDraw draw;
    require(draw.vertices().empty(), "New debug batch must be empty");
    require(draw.line(lower, upper, color), "Valid line was rejected");
    const auto vertices = draw.vertices();
    require(vertices.size() == 2, "Line must store one vertex pair");
    require(vertices[0].position == lower && vertices[1].position == upper, "Line endpoints changed");
    require(vertices[0].colorLinear == color && vertices[1].colorLinear == color, "Line color changed");
}

void checkBox()
{
    DebugDraw draw;
    require(draw.box(lower, upper, color), "Valid box was rejected");
    const auto vertices = draw.vertices();
    require(vertices.size() == 24, "Box must contain twelve edges");
    std::set<std::pair<Position, Position>> edges;
    for (std::size_t i = 0; i < vertices.size(); i += 2) {
        const auto& from = vertices[i];
        const auto& to = vertices[i + 1];
        require(from.colorLinear == color && to.colorLinear == color, "Box edge color changed");
        unsigned changedAxes{};
        for (std::size_t axis = 0; axis < lower.size(); ++axis) {
            require((from.position[axis] == lower[axis] || from.position[axis] == upper[axis]) &&
                    (to.position[axis] == lower[axis] || to.position[axis] == upper[axis]),
                    "Box edges must connect corners");
            changedAxes += static_cast<unsigned>(from.position[axis] != to.position[axis]);
        }
        require(changedAxes == 1, "Box edge must follow one axis");
        const auto [first, second] = std::minmax(from.position, to.position);
        require(edges.emplace(first, second).second, "Duplicate box edge");
    }
}

void checkInvalidInputs()
{
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    DebugDraw draw;
    require(draw.line(lower, upper, color), "Could not seed debug batch");
    require(!draw.line({nan, 0.0f, 0.0f}, upper, color), "Line accepted a NaN endpoint");
    require(!draw.line(lower, {0.0f, 0.0f, infinity}, color), "Line accepted an infinite endpoint");
    require(!draw.line(lower, upper, {nan, 0.0f, 0.0f, 1.0f}), "Line accepted a NaN color");
    require(!draw.line(lower, upper, {1.1f, 0.0f, 0.0f, 1.0f}), "Line accepted an out-of-range color");
    require(!draw.box(lower, upper, {0.0f, 0.0f, 0.0f, -0.1f}), "Box accepted an out-of-range alpha");
    require(!draw.box({-infinity, -2.0f, -3.0f}, upper, color), "Box accepted an infinite corner");
    require(!draw.box(upper, lower, color), "Box accepted inverted extents");
    require(!draw.box(lower, {4.0f, 5.0f, -3.0f}, color), "Box accepted a zero extent");
    const auto vertices = draw.vertices();
    require(vertices.size() == 2 && vertices[0].position == lower && vertices[1].position == upper,
            "Rejecting invalid input changed the stored line");
}

void checkCapacity()
{
    DebugDraw draw;
    constexpr std::size_t boxVertexCount = 24;
    const auto fillTo = [&](std::size_t target) {
        while (draw.vertices().size() < target) {
            require(draw.line(lower, upper, color), "Line was rejected below batch capacity");
        }
    };

    fillTo(maxDebugVertices - boxVertexCount + 2);
    const auto originalSize = draw.vertices().size();
    require(!draw.box(lower, upper, color), "Box fit with fewer than twelve free edge slots");
    require(draw.vertices().size() == originalSize, "Capacity failure added a partial box");
    fillTo(maxDebugVertices);
    require(!draw.line(lower, upper, color), "Line exceeded batch capacity");
    require(draw.vertices().size() == maxDebugVertices, "Line capacity failure changed the batch size");

    draw.clear();
    require(draw.vertices().empty(), "Clearing batch did not reset the vertex count");
    fillTo(maxDebugVertices - boxVertexCount);
    require(draw.box(lower, upper, color), "Box was rejected with exact remaining capacity");
    require(draw.vertices().size() == maxDebugVertices, "Box failed to use the last twelve edge slots");
}

} // namespace

int main() try
{
    checkLine();
    checkBox();
    checkInvalidInputs();
    checkCapacity();
    std::cout << "Debug line batch geometry and validation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
