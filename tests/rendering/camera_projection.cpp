#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/frustum.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using kinetik::rendering::perspectiveProjection;
using Matrix = std::array<float, 16>;
using Point = std::array<double, 4>;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

Point project(const Matrix& matrix, const Point& point)
{
    Point clip{};
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            clip[row] += matrix[column * 4 + row] * point[column];
        }
    }
    return clip;
}

void checkFrustum()
{
    constexpr auto fov = std::numbers::pi_v<float> / 2.0f;
    constexpr float aspect = 2.0f;
    constexpr float nearPlane = 0.25f;
    constexpr float farPlane = 125.0f;
    constexpr double tolerance = 1e-6;
    const auto matrix = perspectiveProjection(fov, aspect, nearPlane, farPlane);
    const auto nearClip = project(matrix, {0.0, 0.0, -nearPlane, 1.0});
    const auto farClip = project(matrix, {0.0, 0.0, -farPlane, 1.0});
    const auto middleClip = project(matrix, {0.0, 0.0, -1.0, 1.0});
    require(nearClip[3] == nearPlane && farClip[3] == farPlane, "Camera forward must be -Z");
    require(std::abs(nearClip[2] / nearClip[3]) < tolerance, "Near plane must project to depth zero");
    require(std::abs(farClip[2] / farClip[3] - 1.0) < tolerance, "Far plane must project to depth one");
    require(middleClip[2] / middleClip[3] > 0.0 && middleClip[2] / middleClip[3] < 1.0,
            "Points inside the frustum must project inside the depth range");

    const auto halfHeight = nearPlane * std::tan(static_cast<double>(fov) / 2.0);
    const auto corner = project(matrix, {aspect * halfHeight, halfHeight, -nearPlane, 1.0});
    require(std::abs(corner[0] / corner[3] - 1.0) < tolerance, "Horizontal scale must account for width / height");
    require(std::abs(corner[1] / corner[3] + 1.0) < tolerance, "Positive view Y must map to negative Vulkan NDC Y");

    const auto wideDepth = perspectiveProjection(fov, aspect, 1e32f, 2e32f);
    require(std::ranges::all_of(wideDepth, [](float value) { return std::isfinite(value); }),
            "Representable large distances must not overflow intermediate arithmetic");
}

void expectInvalid(float fov, float aspect, float nearPlane, float farPlane)
{
    try {
        static_cast<void>(perspectiveProjection(fov, aspect, nearPlane, farPlane));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Invalid perspective projection was accepted"};
}

void checkCulling()
{
    kinetik::rendering::MeshBounds box{{0, 0, 0}, {0, 0, 0}};
    box.include({-1, -1, -1});
    box.include({1, 1, 1});
    constexpr Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    for (int plane = 0; plane < 6; ++plane) {
        auto matrix = identity;
        const int axis = plane / 2;
        const float sign = plane % 2 ? 1.f : -1.f;
        matrix[12 + axis] = plane == 4 ? -1.f : sign * 2.f;
        require(!box.outsideFrustum(matrix), "Touching a clip plane must remain visible");
        matrix[12 + axis] += sign * 0.01f;
        require(box.outsideFrustum(matrix), "Missed a separating clip plane");
    }
    auto projection = perspectiveProjection(1.f, 1.f, 0.1f, 100.f);
    require(!box.outsideFrustum(projection), "Box containing camera disappeared");
    projection[15] = -2;
    require(box.outsideFrustum(projection), "Box behind camera survived culling");
    auto mirrored = identity;
    mirrored[0] = -2;
    mirrored[4] = 1;
    mirrored[12] = 3.9f;
    require(!box.outsideFrustum(mirrored), "Mirrored, sheared box disappeared");
}

void checkInvalidInputs()
{
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float maximum = std::numeric_limits<float>::max();
    constexpr float smallest = std::numeric_limits<float>::denorm_min();
    constexpr float pi = std::numbers::pi_v<float>;
    expectInvalid(0.0f, 1.0f, 0.1f, 100.0f);
    expectInvalid(pi, 1.0f, 0.1f, 100.0f);
    expectInvalid(nan, 1.0f, 0.1f, 100.0f);
    expectInvalid(1.0f, -1.0f, 0.1f, 100.0f);
    expectInvalid(1.0f, infinity, 0.1f, 100.0f);
    expectInvalid(1.0f, 1.0f, 0.0f, 100.0f);
    expectInvalid(1.0f, 1.0f, 0.1f, 0.1f);
    expectInvalid(1.0f, 1.0f, 0.1f, infinity);
    expectInvalid(smallest, 1.0f, 0.1f, 100.0f);
    expectInvalid(1.0f, smallest, 0.1f, 100.0f);
    expectInvalid(std::nextafter(pi, 0.0f), maximum, 0.1f, 100.0f);
    expectInvalid(1.0f, 1.0f, std::nextafter(maximum, 0.0f), maximum);
    expectInvalid(1.0f, 1.0f, 0.1f, maximum);
}

} // namespace

int main() try
{
    checkFrustum();
    checkCulling();
    checkInvalidInputs();
    std::cout << "Perspective frustum and parameter validation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
