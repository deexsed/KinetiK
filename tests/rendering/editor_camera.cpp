#include <kinetik/rendering/editor_camera.hpp>
#include <kinetik/rendering/scene_bounds.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using kinetik::rendering::EditorCamera;
using Matrix = std::array<float, 16>;
using Position = std::array<float, 3>;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

double clipCoordinate(const Matrix& matrix, Position point, std::size_t row)
{
    return static_cast<double>(matrix[row]) * point[0] + static_cast<double>(matrix[4 + row]) * point[1] +
           static_cast<double>(matrix[8 + row]) * point[2] + matrix[12 + row];
}

void requireCentred(const Matrix& matrix, Position position, double distance)
{
    const auto w = clipCoordinate(matrix, position, 3);
    require(std::abs(w - distance) < 1e-5, "Pivot depth differs from dolly distance");
    require(std::abs(clipCoordinate(matrix, position, 0) / w) < 1e-5 &&
                std::abs(clipCoordinate(matrix, position, 1) / w) < 1e-5,
            "Pivot is not at the viewport centre");
    const auto depth = clipCoordinate(matrix, position, 2) / w;
    require(depth > 0.0 && depth < 1.0, "Pivot is outside Vulkan clipping depth");
}

void checkOrbitAndFocus()
{
    EditorCamera camera;
    const auto initial = camera.viewProjection(1.0f);
    requireCentred(initial, {}, 6.0);
    require(initial[7] < 0.0f && initial[5] < 0.0f,
            "The initial camera must look down with Vulkan Y orientation");
    require(camera.orbit(150.0, -25.0), "Orbit ignored pointer movement");
    const auto orbited = camera.viewProjection(1.0f);
    require(orbited != initial, "Orbit did not change the projected scene");
    requireCentred(orbited, {}, 6.0);

    constexpr Position focus{7.0f, -3.0f, 4.0f};
    require(camera.frame(focus), "Camera could not focus an off-centre world point");
    const auto framed = camera.viewProjection(1.0f);
    requireCentred(framed, focus, 6.0);
    require(std::equal(framed.begin(), framed.begin() + 12, orbited.begin()), "Focusing changed the camera orientation");
    require(!camera.frame(focus), "Focusing the current pivot reported a change");
}

void checkPan()
{
    EditorCamera camera;
    require(camera.orbit(113.0, 51.0), "Cannot prepare an oblique camera");
    const auto angled = camera;
    for (float height : {540.0f, 1080.0f}) {
        camera = angled;
        constexpr float aspect = 16.0f / 9.0f;
        require(camera.pan(63.0, -27.0, height), "Pan ignored pointer movement");
        const auto matrix = camera.viewProjection(aspect);
        const auto w = clipCoordinate(matrix, {}, 3);
        const auto dx = clipCoordinate(matrix, {}, 0) / w * height * aspect / 2.0;
        const auto dy = clipCoordinate(matrix, {}, 1) / w * height / 2.0;
        require(std::abs(dx - 63.0) < 1e-4 && std::abs(dy + 27.0) < 1e-4,
                "Pan does not track the pointer on the pivot plane");
    }
}

void checkAbsoluteOrbit()
{
    EditorCamera camera;
    const auto initial = camera;
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();
    require(!camera.setOrbit(nan, 0, 5) && !camera.setOrbit(1, nan, 5) && !camera.setOrbit(1, 0, -1) &&
                camera == initial, "Invalid absolute orbit partially moved the camera");
    constexpr Position pivot{4, 1, -8};
    require(camera.frame(pivot) && camera.setOrbit(std::numbers::pi / 2, 0, 8) &&
                !camera.setOrbit(std::numbers::pi / 2, 0, 8), "Absolute camera pose was not stable");
    const auto view = camera.viewProjection(1.0f);
    requireCentred(view, pivot, 8);
    require(clipCoordinate(view, {5, 1, -8}, 3) < 8 && clipCoordinate(view, {4, 1, -7}, 0) < 0,
            "Positive yaw failed to place the camera on the +X axis");
}

void checkBoundsAndInvalidInput()
{
    EditorCamera camera;
    const auto initial = camera;
    constexpr auto infinity = std::numeric_limits<double>::infinity();
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();
    constexpr auto large = std::numeric_limits<double>::max();
    require(!camera.orbit(infinity, 0.0) && !camera.orbit(0.0, 0.0) && !camera.pan(1.0, 1.0, 0.0) &&
                !camera.pan(large, 0.0, 1.0) && !camera.zoom(nan) && !camera.zoom(0.0) &&
                !camera.frame({10001.0f, 0.0f, 0.0f}) && !camera.frame({0.0f, 0.0f, std::numeric_limits<float>::infinity()}) &&
                camera == initial,
            "Invalid or zero input changed the camera");
    require(camera.orbit(0.0, large) && !camera.orbit(0.0, large), "Pitch exceeds its pole limit");
    requireCentred(camera.viewProjection(1.0f), {}, 6.0);
    require(camera.zoom(1.0), "Dolly did not respond to one wheel step");
    requireCentred(camera.viewProjection(1.0f), {}, 6.0 * std::exp(-0.18));
    require(camera.zoom(large) && !camera.zoom(large), "Dolly exceeds the minimum distance");
    requireCentred(camera.viewProjection(1.0f), {}, 0.25);
    require(camera.zoom(-large) && !camera.zoom(-large), "Dolly exceeds the maximum distance");
    requireCentred(camera.viewProjection(1.0f), {}, 400.0);
}

void checkAspectValidation()
{
    EditorCamera camera;
    require(camera.frame({10000.0f, 0.0f, 0.0f}), "Valid focus declined");
    for (const auto aspect : {0.0f, 1e-36f}) {
        bool rejected = false;
        try {
            static_cast<void>(camera.viewProjection(aspect));
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Invalid aspect or overflowing view projection accepted");
    }
}

void checkSphereFraming()
{
    EditorCamera camera;
    const auto initial = camera;
    constexpr std::array pivot{2.0f, 1.0f, -3.0f};
    require(!camera.frameSphere(pivot, 1.0, 0.0) && camera == initial,
            "Invalid sphere aspect changed the camera");
    constexpr float aspect = 0.6f;
    require(camera.frameSphere(pivot, 1.0, aspect), "Camera did not frame the preview sphere");
    const auto matrix = camera.viewProjection(aspect);
    const auto edge = std::array{pivot[0] + 1.0f, pivot[1], pivot[2]};
    require(std::abs(clipCoordinate(matrix, pivot, 0)) < 1e-5 &&
                std::abs(clipCoordinate(matrix, edge, 0)) < clipCoordinate(matrix, edge, 3),
            "Preview sphere was not centred inside the narrow viewport");
}

void checkSceneFraming()
{
    using kinetik::rendering::SceneBounds;
    SceneBounds scene;
    require(!scene.box(), "An empty scene has no camera target");
    SceneBounds local;
    local.include({-2, -1, -3});
    local.include({2, 1, 3});
    // A quarter turn around Y, a negative scale on X and a translation.
    std::array<double, 16> transform{0, 0, 2, 0, 0, 3, 0, 0, 1, 0, 0, 0, 50, 5, -30, 1};
    require(scene.include(local, transform), "Could not transform model bounds");
    scene.include({-7, 0, -30});
    const auto box = scene.box();
    require(box && box->centre == Position{23, 4, -30} &&
                box->halfExtents == std::array{30.0, 4.0, 4.0}, "Framing omitted a model or collider");
    transform[12] = std::numeric_limits<double>::infinity();
    require(!scene.include(local, transform) && scene.box()->centre == box->centre,
            "Rejected transform changed the camera target");
    for (const float aspect : {0.7f, 1.8f}) {
        EditorCamera camera;
        require(camera.frameBox(*box, aspect), "Scene framing failed");
        const auto framed = camera;
        require(!camera.frameBox(*box, 0) && !camera.frameBox({{}, {-1, 2, 3}}, aspect) && camera == framed,
                "Invalid scene bounds changed the camera");
        const auto projection = camera.viewProjection(aspect);
        double fill = 0;
        for (const float x : {-7.f, 53.f}) {
            for (const float y : {0.f, 8.f}) {
                for (const float z : {-34.f, -26.f}) {
                    const Position corner{x, y, z};
                    const auto w = clipCoordinate(projection, corner, 3);
                    fill = std::max<double>(fill, std::abs(clipCoordinate(projection, corner, 0)) / w);
                    require(std::abs(clipCoordinate(projection, corner, 0)) < w &&
                                std::abs(clipCoordinate(projection, corner, 1)) < w &&
                                clipCoordinate(projection, corner, 2) > 0 && clipCoordinate(projection, corner, 2) < w,
                            "A scene corner was clipped");
                }
            }
        }
        require(fill > 0.85 && fill < 0.9, "Wide scene was not fitted to the viewport with padding");
    }
}

} // namespace

int main() try
{
    checkOrbitAndFocus();
    checkAbsoluteOrbit();
    checkPan();
    checkBoundsAndInvalidInput();
    checkAspectValidation();
    checkSphereFraming();
    checkSceneFraming();
    std::cout << "Editor camera orbit, pan, dolly and focus passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
