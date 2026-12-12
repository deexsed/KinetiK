#include "network_scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using namespace kinetik;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void posedScene()
{
    constexpr core::Uuid decoration{std::byte{1}}, wall{std::byte{2}}, car{std::byte{3}}, box{std::byte{4}};
    constexpr float half = 0.70710678F;
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr world::AffineMatrix source{0, 2, 0, 0, 3, 0, 0, 0, 0, 0, 4, 0, 10, 21, 30, 1};
    serialization::MapPackage map{};
    map.entityIds = {decoration, wall, car, box};
    map.instances = {{wall, wall, source}, {car, car, source}};
    map.bodies = {{wall, world::MotionType::staticBody, 1, false, 0, world::DestructibleSegment{}},
                  {car, world::MotionType::kinematic, 1, false, 0}, {box, world::MotionType::dynamic, 1, false, 0}};
    const std::array meshes{rendering::SolidMeshInstance{0, source},
                            rendering::SolidMeshInstance{1, source, world::SurfaceFinish::chalk}};
    const std::array boxes{serialization::StaticBox{wall, {}, {1, 1, 1}, identity},
                           serialization::StaticBox{car, {10, 20, 30}, {2, 3, 4}, {0, 0, half, half}},
                           serialization::StaticBox{box, {0, 3, 0}, {1, 1, 1}, identity}};
    const std::array poses{network::Actor{3, {4, 5, 6}}, network::Actor{4, {0, 1, 0}, {0, 1, 0, 0}}};
    sandbox::NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; });
    scene.apply(poses);
    constexpr world::AffineMatrix expected{2, 0, 0, 0, 0, -3, 0, 0, 0, 0, 4, 0, 5, 5, 6, 1};
    const auto matches = [&](const auto& matrix) {
        return std::ranges::equal(matrix, expected, [](double a, double b) { return std::abs(a - b) < 1e-9; });
    };
    require(scene.instances.size() == 2 && scene.instances.front().worldFromModel == source &&
                matches(scene.instances.back().worldFromModel), "Pose lost a pivot, rotation, scale or reflection");
    require(scene.boxes[1].center == poses[0].position && scene.boxes[1].rotation == poses[0].rotation &&
                scene.boxes[2].center == poses[1].position && scene.boxes[2].rotation == poses[1].rotation,
            "Collider poses differ from sampled actors");
    scene.apply(poses);
    require(matches(scene.instances.back().worldFromModel), "Repeated presentation accumulated a transform");
    const auto destroyed = [&](const auto& id) { return id == wall; };
    scene.synchronize(map, boxes, meshes, 1, destroyed);
    scene.apply(poses);
    require(scene.visibleBoxes == std::vector<std::size_t>{1, 2} && scene.instances.size() == 1 &&
                scene.instances.front().meshIndex == 1 && scene.instances.front().finish == world::SurfaceFinish::chalk &&
                matches(scene.instances.front().worldFromModel), "Destruction broke collider or GPU mesh bindings");
    sandbox::NetworkScene late;
    late.synchronize(map, boxes, meshes, 1, destroyed);
    late.apply(poses);
    require(late.visibleBoxes == scene.visibleBoxes && late.instances.size() == 1 &&
                matches(late.instances.front().worldFromModel), "Late join briefly restored a destroyed segment");
    try {
        scene.apply(std::array{network::Actor{2}, network::Actor{4}});
    } catch (const std::runtime_error&) {
        require(matches(scene.instances.front().worldFromModel), "Rejected snapshot changed the scene");
        return;
    }
    throw std::runtime_error{"Accepted an unbound actor"};
}

} // namespace

int main() try
{
    posedScene();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
