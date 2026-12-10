#include "translate_gizmo.hpp"

#include <kinetik/rendering/editor_camera.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kinetik::studio;
using kinetik::rendering::EditorCamera;
using Matrix = std::array<float, 16>;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void near(double result, double expected, const char* message)
{
    require(std::abs(result - expected) < 1e-8, message);
}

ScreenPoint project(const Matrix& matrix, const WorldPoint& point, double width, double height)
{
    const auto component = [&](std::size_t row) {
        return matrix[12 + row] + matrix[row] * point[0] + matrix[4 + row] * point[1] + matrix[8 + row] * point[2];
    };
    const auto w = component(3);
    return {(component(0) / w + 1.0) * width / 2.0, (component(1) / w + 1.0) * height / 2.0};
}

void checkProjectionAndPick()
{
    const auto projection = kinetik::rendering::perspectiveProjection(std::numbers::pi_v<float> / 3.0f, 2.0f, 0.1f, 1000.0f);
    constexpr WorldPoint center{0.0, 0.0, -6.0};
    const auto handles = translationHandles(projection, center, 800.0, 400.0);
    require(handles[0] && handles[1] && !handles[2], "Unexpected handles for a head-on Z axis");
    const auto& x = *handles[0];
    const auto& y = *handles[1];
    near(x.screenEnd[0] - x.screenStart[0], 68.0, "X handle has the wrong logical size");
    near(y.screenStart[1] - y.screenEnd[1], 68.0, "Y handle does not follow Vulkan screen orientation");
    require(x.start == center && x.end[1] == center[1] && x.end[2] == center[2], "X endpoint left its world axis");
    require(x.screenStart == ScreenPoint{400.0, 200.0}, "World origin did not project to the viewport center");

    const auto pick = pickTranslationHandle(handles, {440.0, 196.0});
    require(pick && pick->axis == 0, "Pointer within hit tolerance did not pick X");
    require(!pickTranslationHandle(handles, x.screenStart), "Shared handle origin is ambiguous");
    require(!pickTranslationHandle(handles, {440.0, 189.0}), "Pointer outside hit tolerance selected a handle");
    require(!pickTranslationHandle(handles, {std::numeric_limits<double>::quiet_NaN(), 200.0}),
            "Invalid pointer selected a handle");

    const auto highDpi = translationHandles(projection, center, 1200.0, 600.0);
    require(highDpi[0].has_value(), "Larger viewport lost an axis");
    near(highDpi[0]->screenEnd[0] - highDpi[0]->screenStart[0], 68.0, "Handle size is not viewport independent");
}

void checkPerspectiveDrag()
{
    EditorCamera camera;
    require(camera.orbit(102.0, 48.0), "Cannot set an oblique camera");
    const auto projection = camera.viewProjection(1.6f);
    constexpr WorldPoint center{0.31, 0.62, -0.15};
    constexpr double width = 800.0;
    constexpr double height = 500.0;
    const auto handles = translationHandles(projection, center, width, height);
    unsigned perspectiveAxes = 0;
    for (const auto& handle : handles) {
        if (!handle || std::abs(handle->clipWEnd - handle->clipWStart) <= 0.05) {
            continue;
        }
        ++perspectiveAxes;
        const auto axis = handle->axis;
        const auto extent = handle->end[axis] - center[axis];
        const auto pointAlong = [&](double factor) {
            auto world = center;
            world[axis] += extent * factor;
            return project(projection, world, width, height);
        };
        const auto pressed = pointAlong(0.37);
        for (const auto target : {-0.23, 0.54, 1.21}) {
            const auto delta = translationDelta(*handle, pressed, pointAlong(target), std::nullopt);
            require(delta.has_value(), "Perspective-correct axis drag was rejected");
            near(*delta, (target - 0.37) * extent, "Axis drag does not invert its world projection");
        }
        const auto horizontal = handle->screenEnd[0] - handle->screenStart[0];
        const auto vertical = handle->screenEnd[1] - handle->screenStart[1];
        const auto perpendicular = translationDelta(*handle, pressed, {pressed[0] - vertical, pressed[1] + horizontal}, 0.25);
        require(perpendicular == 0.0, "A perpendicular drag must not trigger snap");
    }
    require(perspectiveAxes >= 2, "The fixture did not exercise enough varying-depth axes");
}

void checkSnappingAndBounds()
{
    const TranslateHandle handle{0, {-0.22, 0.0, 0.0}, {0.78, 0.0, 0.0}, {100.0, 100.0}, {168.0, 100.0}, 1.0, 1.0};
    const ScreenPoint pressed{130.0, 100.0};
    require(translationDelta(handle, pressed, pressed, 0.25) == 0.0, "Snap changed a stationary coordinate");
    const auto positive = translationDelta(handle, pressed, {130.0 + 68.0 * 0.51, 100.0}, 0.25);
    const auto negative = translationDelta(handle, pressed, {130.0 - 68.0 * 0.19, 100.0}, 0.25);
    require(positive && negative, "Snap rejected representable coordinates");
    near(handle.start[0] + *positive, 0.25, "Positive target was not snapped to an absolute grid coordinate");
    near(handle.start[0] + *negative, -0.50, "Negative target was not snapped to an absolute grid coordinate");
    require(!translationDelta(handle, pressed, {150.0, 100.0}, 0.0), "Zero snap step was accepted");
    require(!translationDelta(handle, pressed, {std::numeric_limits<double>::infinity(), 100.0}, std::nullopt),
            "Nonfinite pointer was accepted");

    auto singular = handle;
    singular.clipWStart = 3.0;
    require(!translationDelta(singular, pressed, {66.0, 100.0}, std::nullopt), "Singular projection branch was accepted");
    require(!translationDelta(singular, pressed, {40.0, 100.0}, std::nullopt), "Drag crossed the projection pole");
    singular.axis = 3;
    require(!translationDelta(singular, pressed, {130.0, 100.0}, std::nullopt), "Invalid world axis was accepted");

    auto projection = kinetik::rendering::perspectiveProjection(std::numbers::pi_v<float> / 3.0f, 1.0f, 0.1f, 10.0f);
    const auto none = [&](const WorldPoint& center, double width, double height) {
        const auto handles = translationHandles(projection, center, width, height);
        return std::ranges::none_of(handles, [](const auto& entry) { return entry.has_value(); });
    };
    require(none({0.0, 0.0, 3.0}, 400.0, 400.0), "Camera-backwards point produced handles");
    require(none({0.0, 0.0, -20.0}, 400.0, 400.0), "Far-clipped point produced handles");
    require(none({0.0, 0.0, -0.01}, 400.0, 400.0), "Near-clipped point produced handles");
    require(none({100.0, 0.0, -3.0}, 400.0, 400.0), "Offscreen point produced handles");
    require(none({0.0, 0.0, -3.0}, 0.0, 400.0), "Empty viewport produced handles");
    projection[7] = std::numeric_limits<float>::quiet_NaN();
    require(none({0.0, 0.0, -3.0}, 400.0, 400.0), "Invalid camera projection produced handles");
}

} // namespace

int main() try
{
    checkProjectionAndPick();
    checkPerspectiveDrag();
    checkSnappingAndBounds();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
