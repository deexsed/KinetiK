#include "rotate_gizmo.hpp"
#include "scale_gizmo.hpp"
#include "scene_picking.hpp"

#include <kinetik/rendering/editor_camera.hpp>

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

void near(double value, double expected, const char* message)
{
    require(std::abs(value - expected) < 1e-8, message);
}

ScreenPoint project(const Matrix& matrix, const WorldPoint& point, double width, double height)
{
    const auto component = [&](std::size_t row) {
        return matrix[12 + row] + matrix[row] * point[0] + matrix[4 + row] * point[1] + matrix[8 + row] * point[2];
    };
    const double w = component(3);
    return {(component(0) / w + 1.0) * width / 2.0, (component(1) / w + 1.0) * height / 2.0};
}

void checkFacingRing()
{
    const auto projection = kinetik::rendering::perspectiveProjection(std::numbers::pi_v<float> / 3.0f, 2.0f, 0.1f, 100.0f);
    const auto handles = rotationHandles(projection, {0.0, 0.0, -6.0}, worldGizmoAxes, 800.0, 400.0);
    require(!handles[0] && !handles[1] && handles[2], "An edge-on ring was not hidden");
    const auto& visible = *handles[2];
    require(visible.points.front() == visible.points.back() && visible.screenPoints.front() == visible.screenPoints.back(),
            "Rotation ring is open");
    near(visible.screenPoints[0][0], 468.0, "Facing ring has the wrong logical radius");
    near(visible.screenPoints[12][1], 132.0, "Positive ring angle has the wrong orientation");
    const auto pick = pickRotationHandle(handles, {470.0, 201.0});
    require(pick && pick->axis == 2, "Pointer within hit tolerance missed the ring");
    require(!pickRotationHandle(handles, {400.0, 200.0}), "Ring center was incorrectly picked");
    require(!pickRotationHandle(handles, {478.0, 200.0}), "Pointer outside tolerance picked the ring");
    require(!rotationDelta(visible, visible.screenPoints[0], {400.0, 200.0}), "Ring center has no angular direction");
    require(rotationDelta(visible, visible.screenPoints[15], visible.screenPoints[15]) == 0.0,
            "Stationary pointer changed rotation");
    const auto wrapped = rotationDelta(visible, visible.screenPoints[23], visible.screenPoints[26]);
    require(wrapped.has_value(), "Rotation across the angular seam failed");
    near(*wrapped, std::numbers::pi / 8.0, "Rotation did not wrap across the angular seam");
}

void checkPerspectiveRing()
{
    EditorCamera camera;
    require(camera.orbit(111.0, 53.0), "Cannot set an oblique camera");
    const auto projection = camera.viewProjection(1.6f);
    constexpr GizmoAxes sheared{{{1.0, 0.0, 0.0}, {0.6, 0.8, 0.0}, {0.0, 0.6, -0.8}}};
    constexpr WorldPoint center{0.31, 0.62, -0.15};
    constexpr double width = 800.0;
    constexpr double height = 500.0;
    const auto handles = rotationHandles(projection, center, sheared, width, height);
    unsigned tested = 0;
    for (const auto& handle : handles) {
        if (!handle) {
            continue;
        }
        ++tested;
        const auto pressed = project(projection, handle->points[7], width, height);
        const auto current = project(projection, handle->points[20], width, height);
        const auto angle = rotationDelta(*handle, pressed, current);
        require(angle.has_value(), "Camera failed to intersect an oblique ring plane");
        near(*angle, 2.0 * std::numbers::pi * 13.0 / 48.0, "Perspective changed the ring's local angle");
        const auto preview = rotationPoint(*handle, current);
        require(preview.has_value(), "Expected a preview point on the original ring");
        for (std::size_t axis = 0; axis < preview->size(); ++axis) {
            near((*preview)[axis], handle->points[20][axis], "Preview point left the oblique ring");
        }
    }
    require(tested >= 2, "The fixture did not exercise enough oblique rings");

    const auto empty = rotationHandles(projection, center, sheared, 0.0, height);
    require(!empty[0] && !empty[1] && !empty[2], "An empty viewport showed a ring");
    auto invalid = projection;
    invalid[3] = std::numeric_limits<float>::quiet_NaN();
    const auto noProjection = rotationHandles(invalid, center, sheared, width, height);
    require(!noProjection[0] && !noProjection[1] && !noProjection[2], "A malformed projection showed a ring");
}

void checkAxisScale()
{
    EditorCamera camera;
    require(camera.orbit(101.0, 35.0), "Cannot set an oblique camera");
    const auto projection = camera.viewProjection(1.6f);
    constexpr GizmoAxes localAxes{{{-0.6, 0.8, 0.0}, {0.8, 0.6, 0.0}, {0.0, 0.0, -1.0}}};
    constexpr WorldPoint center{0.25, 0.45, 0.75};
    const auto handles = translationHandles(projection, center, localAxes, 800.0, 500.0);
    require(handles[0].has_value(), "A rotated local axis was not projected");
    const auto& handle = *handles[0];
    require(handle.axis == 0 && handle.end[0] < center[0] && handle.end[1] > center[1] && handle.end[2] == center[2],
            "Scale handle lost its local basis");
    const auto picked = pickScaleHandle(handles, projection, 800.0, 500.0, handle.screenEnd);
    require(picked && picked->axis == handle.axis, "The projected Scale box did not select its local axis");
    const ScreenPoint shaft{(handle.screenStart[0] + handle.screenEnd[0]) / 2.0,
                            (handle.screenStart[1] + handle.screenEnd[1]) / 2.0};
    std::array<std::optional<TranslateHandle>, 3> single{handle, {}, {}};
    require(pickTranslationHandle(single, shaft).has_value() &&
            !pickScaleHandle(single, projection, 800.0, 500.0, shaft),
            "Scale picked the shaft instead of its projected box");
    const std::array asymmetricBounds{-1.5, 3.0};
    require(scaleAnchor(asymmetricBounds, 2.0) == -1.5 && scaleAnchor(asymmetricBounds, -2.0) == 3.0 &&
            scaleAnchor(std::nullopt, 2.0) == 0.0, "Scale did not select the opposite local bound");
    constexpr Matrix unitProjection{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f,
                                    0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    const TranslateHandle farBox{0, {0.0, 0.0, 0.75}, {0.2, 0.0, 0.75}, {400.0, 250.0}, {480.0, 250.0}, 1.0, 1.0};
    const TranslateHandle nearBox{1, {0.0, 0.0, 0.25}, {0.2, 0.0, 0.25}, {400.0, 250.0}, {480.0, 250.0}, 1.0, 1.0};
    const std::array<std::optional<TranslateHandle>, 3> overlap{farBox, nearBox, {}};
    const auto front = pickScaleHandle(overlap, unitProjection, 800.0, 500.0, farBox.screenEnd);
    require(front && front->axis == 1, "Overlapping Scale boxes did not select the nearer box");
    const auto pointAlong = [&](double factor) {
        auto world = center;
        for (std::size_t component = 0; component < world.size(); ++component) {
            world[component] += (handle.end[component] - center[component]) * factor;
        }
        return project(projection, world, 800.0, 500.0);
    };
    const auto pressed = pointAlong(0.25);
    const auto stretched = scaleFactor(handle, pressed, pointAlong(1.0));
    require(stretched.has_value(), "Scale refused a perspective drag along a local axis");
    near(*stretched, 1.75, "Scale did not use signed travel along the local axis");
    require(scaleFactor(handle, pressed, pressed) == 1.0, "A stationary pointer changed scale");
    require(scaleFactor(handle, pressed, pointAlong(-1.0)) == 0.01, "Compression crossed the positive scale floor");
    require(!translationDelta(handle, pressed, pointAlong(1.0), 1.0), "A skewed handle accepted world-grid snapping");

    const TranslateHandle fixedDepth{0, {0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0}, {68.0, 0.0}, 1.0, 1.0};
    require(scaleFactor(fixedDepth, {30.0, 0.0}, {10000.0, 0.0}) == 100.0, "Scaling exceeded its maximum factor");
    require(!scaleFactor(fixedDepth, {30.0, 0.0}, {std::numeric_limits<double>::infinity(), 0.0}),
            "Scale accepted an invalid pointer");
}

void checkScenePicking()
{
    using kinetik::core::Uuid;
    using kinetik::serialization::Mesh;
    constexpr Uuid farId{std::byte{1}};
    constexpr Uuid nearId{std::byte{2}};
    constexpr Uuid tiedId{std::byte{3}};
    constexpr Matrix projection{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    constexpr std::array<double, 16> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    constexpr std::array<double, 16> far{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.75, 1};
    constexpr std::array<double, 16> nearMirrored{-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0.25, 1};
    const Mesh mesh{
        {{{10.0f, 10.0f, 10.0f}}, {{-0.65f, -0.6f, 0.0f}}, {{0.65f, -0.6f, 0.0f}}, {{0.0f, 0.6f, 0.0f}}},
        {1, 2, 3}, {{0, 3}}};
    const std::array instances{ScenePickInstance{mesh, far, farId}, ScenePickInstance{mesh, nearMirrored, nearId},
                               ScenePickInstance{mesh, nearMirrored, tiedId}};
    constexpr double width = 800;
    constexpr double height = 500;
    require(pickSceneMesh(instances, projection, width, height, {400.0, 250.0}) == nearId,
            "Picking ignored depth, draw order or a reflected and flattened mesh");
    require(!pickSceneMesh(instances, projection, width, height, {600.0, 375.0}),
            "A click inside the mesh bounds picked the empty part outside its indexed triangle");
    require(!pickSceneMesh(instances, projection, width, height, {-1.0, 250.0}),
            "Picking accepted a point outside the viewport");

    const Mesh gap{
        {{{-.8f, -.6f, .5f}}, {{-.4f, -.6f, .5f}}, {{-.4f, .6f, .5f}},
         {{.4f, -.6f, .5f}}, {{.8f, -.6f, .5f}}, {{.4f, .6f, .5f}}},
        {0, 1, 2, 3, 4, 5, 0, 4, 2}, {{0, 6, 0, {3, 0}}}};
    const std::array withLod{ScenePickInstance{gap, identity, nearId}};
    require(!pickSceneMesh(withLod, projection, width, height, {360.0, 250.0}) &&
            pickSceneMesh(withLod, projection, width, height, {200.0, 250.0}) == nearId,
            "A simplified level changed picking on the original mesh");

    const Mesh crossing{{{{-0.02f, -0.02f, -0.2f}}, {{0.02f, -0.02f, -0.2f}}, {{0.f, 0.02f, 0.002f}}},
                         {0, 1, 2}, {{0, 3}}};
    const std::array split{ScenePickInstance{crossing, identity, nearId}};
    const auto perspective = kinetik::rendering::perspectiveProjection(1.0f, 1.6f, 0.1f, 100.0f);
    const auto visible = project(perspective, {0.0, -0.005, -0.12425}, width, height);
    require(pickSceneMesh(split, perspective, width, height, visible) == nearId,
            "A triangle that crosses the near plane could not be picked on its visible side");
    const auto clipped = project(perspective, {0.0, 0.002, -0.0889}, width, height);
    require(clipped[0] > 0.0 && clipped[0] < width && clipped[1] > 0.0 && clipped[1] < height &&
            !pickSceneMesh(split, perspective, width, height, clipped),
            "Picking accepted a clipped part of a crossing triangle");
}

} // namespace

int main() try
{
    checkFacingRing();
    checkPerspectiveRing();
    checkAxisScale();
    checkScenePicking();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
