#pragma once

#include <kinetik/network/replication.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace kinetik::sandbox {

// KCOL and KMAP are both in world space. Apply the change in the box's
// rigid pose to every basis column and to the offset from the original pivot.
[[nodiscard]] inline world::AffineMatrix posedMesh(const world::AffineMatrix& original,
                                                   const serialization::StaticBox& box,
                                                   const network::Actor& actor)
{
    const auto& [x, y, z, w] = box.rotation;
    const std::array inverse{-x, -y, -z, w};
    auto result = original;
    for (std::size_t column = 0; column < 4; ++column) {
        std::array<double, 3> offset;
        for (std::size_t row = 0; row < 3; ++row) {
            offset[row] = original[4 * column + row] - (column == 3 ? box.center[row] : 0.0F);
        }
        const auto rotated = rendering::rotateOffset(actor.rotation, rendering::rotateOffset(inverse, offset));
        for (std::size_t row = 0; row < 3; ++row) {
            result[4 * column + row] = rotated[row] + (column == 3 ? actor.position[row] : 0.0F);
        }
    }
    return result;
}

// Rebuild visibility only on authoritative destruction changes. Source arrays
// follow the validated manifest order and retain the original GPU mesh indices.
struct NetworkScene {
    std::optional<std::uint64_t> generation;
    std::vector<rendering::SolidMeshInstance> instances;
    std::vector<serialization::StaticBox> boxes;
    std::vector<std::size_t> visibleBoxes;
    rendering::DebugDraw colliders;

    void synchronize(const serialization::MapPackage& map, std::span<const serialization::StaticBox> sourceBoxes,
                     std::span<const rendering::SolidMeshInstance> sourceMeshes, std::uint64_t revision,
                     const auto& destroyed)
    {
        if (generation == revision) {
            return;
        }
        if (map.instances.size() != sourceMeshes.size() || map.bodies.size() != sourceBoxes.size()) {
            throw std::runtime_error{"Network map lost its manifest ordering"};
        }
        boxes.assign(sourceBoxes.begin(), sourceBoxes.end());
        visibleBoxes.clear();
        instances.clear();
        bindings_.clear();
        std::vector<std::optional<std::size_t>> meshIndex(map.instances.size());
        for (std::size_t i = 0; i < map.instances.size(); ++i) {
            if (!destroyed(map.instances[i].entityId)) {
                meshIndex[i] = instances.size();
                instances.push_back(sourceMeshes[i]);
            }
        }
        const network::Roster roster{map};
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& id = boxes[i].id;
            if (destroyed(id)) {
                continue;
            }
            visibleBoxes.push_back(i);
            if (map.bodies[i].motion == world::MotionType::staticBody) {
                continue;
            }
            const auto instance = std::ranges::lower_bound(map.instances, id, {}, &serialization::MapInstance::entityId);
            const auto mesh = instance != map.instances.end() && instance->entityId == id
                ? meshIndex[static_cast<std::size_t>(instance - map.instances.begin())] : std::nullopt;
            bindings_.push_back({roster.actors.at(bindings_.size()), i, mesh, boxes[i],
                                 mesh ? instances[*mesh].worldFromModel : world::AffineMatrix{}});
        }
        generation = revision;
    }

    void apply(std::span<const network::Actor> actors)
    {
        if (!std::ranges::equal(bindings_, actors, {}, &Binding::id, &network::Actor::id)) {
            throw std::runtime_error{"Snapshot body IDs do not match the loaded map"};
        }
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const auto& actor = actors[i];
            const auto& binding = bindings_[i];
            auto& box = boxes[binding.box];
            if (binding.mesh) {
                instances[*binding.mesh].worldFromModel = posedMesh(binding.initial, binding.originalBox, actor);
            }
            box.center = actor.position;
            box.rotation = actor.rotation;
        }
    }

private:
    struct Binding {
        network::NetworkId id;
        std::size_t box;
        std::optional<std::size_t> mesh;
        serialization::StaticBox originalBox;
        world::AffineMatrix initial;
    };
    std::vector<Binding> bindings_;
};

} // namespace kinetik::sandbox
