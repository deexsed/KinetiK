#pragma once

#include "vehicle_parts.hpp"
#include "lineup_visuals.hpp"
#include "team_colors.hpp"
#include "vehicle_visual.hpp"

#include <kinetik/network/replication.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/effects.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace kinetik::sandbox {

// KCOL and KMAP are both in world space. Apply the change in the box's
// rigid pose to every basis column and to the offset from the original pivot.
[[nodiscard]] inline world::AffineMatrix posedMesh(const world::AffineMatrix& original,
                                                   const serialization::StaticBox& box,
                                                   const network::Actor& actor,
                                                   std::optional<PartMotion> motion = std::nullopt)
{
    const auto& [x, y, z, w] = box.rotation;
    const std::array inverse{-x, -y, -z, w};
    auto result = original;
    for (std::size_t column = 0; column < 4; ++column) {
        std::array<double, 3> offset;
        for (std::size_t row = 0; row < 3; ++row) {
            offset[row] = original[4 * column + row] - (column == 3 ? box.center[row] : 0.0F);
        }
        auto local = rendering::rotateOffset(inverse, offset);
        if (motion) {
            if (column == 3) {
                local[1] += motion->lift;
            } else {
                local = rendering::rotateOffset(motion->rotation, local);
            }
        }
        const auto rotated = rendering::rotateOffset(actor.rotation, local);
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
    std::vector<std::size_t> newlyDestroyed;
    std::vector<serialization::StaticBox> decalReceivers;
    rendering::DebugDraw colliders;

    void emitEffects(rendering::DestructionEffects& effects, core::MonotonicClock::time_point now,
                     const serialization::MapPackage& map) const
    {
        for (const auto index : newlyDestroyed) {
            effects.emit(now, boxes[index], map.bodies[index].segment->debrisCount, decalReceivers);
        }
    }

    void synchronize(const serialization::MapPackage& map, std::span<const serialization::StaticBox> sourceBoxes,
                     std::span<const rendering::SolidMeshInstance> sourceMeshes, std::uint64_t revision,
                     const auto& destroyed, std::span<const PartBinding> parts = {})
    {
        newlyDestroyed.clear();
        if (generation == revision) {
            return;
        }
        if (map.instances.size() != sourceMeshes.size() || map.bodies.size() != sourceBoxes.size() ||
            (generation && boxes.size() != sourceBoxes.size())) {
            throw std::runtime_error{"Network map lost its manifest ordering"};
        }
        // The first snapshot is a baseline. Only a previously visible segment
        // can trigger a burst, including when several revisions arrive together.
        for (const auto index : visibleBoxes) {
            if (map.bodies[index].segment && destroyed(sourceBoxes[index].id)) {
                newlyDestroyed.push_back(index);
            }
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
        baseCount_ = instances.size();
        const network::Roster roster{map};
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& id = boxes[i].id;
            if (destroyed(id)) {
                continue;
            }
            visibleBoxes.push_back(i);
            if (map.bodies[i].motion == world::MotionType::staticBody) {
                if (!generation && !map.bodies[i].segment &&
                    std::ranges::binary_search(map.instances, id, {}, &serialization::MapInstance::entityId)) {
                    decalReceivers.push_back(boxes[i]);
                }
                continue;
            }
            const auto instance = std::ranges::lower_bound(map.instances, id, {}, &serialization::MapInstance::entityId);
            const auto mesh = instance != map.instances.end() && instance->entityId == id
                ? meshIndex[static_cast<std::size_t>(instance - map.instances.begin())] : std::nullopt;
            bindings_.push_back({roster.actors.at(bindings_.size()), i, mesh, boxes[i],
                                 mesh ? instances[*mesh].worldFromModel : world::AffineMatrix{}, {}});
        }
        // The immutable part list keeps its order across visibility rebuilds.
        partHistory_.resize(parts.size());
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const auto& part = parts[i];
            const auto owner = std::ranges::find(bindings_, part.body, &Binding::box);
            const auto mesh = meshIndex.at(part.instance);
            if (owner == bindings_.end() || !mesh) {
                throw std::runtime_error{"Bound vehicle part or owner missing from the live scene"};
            }
            owner->parts.push_back({*mesh, instances[*mesh].worldFromModel, part, i});
        }
        generation = revision;
    }

    [[nodiscard]] std::optional<std::size_t> boxIndex(network::NetworkId id) const
    {
        const auto binding = std::ranges::find(bindings_, id, &Binding::id);
        return binding == bindings_.end() ? std::nullopt : std::optional{binding->box};
    }

    void apply(std::span<const network::Actor> actors, std::optional<std::size_t> partsMesh = std::nullopt,
               const game::Lineup* lineup = nullptr)
    {
        if (!std::ranges::equal(bindings_, actors, {}, &Binding::id, &network::Actor::id)) {
            throw std::runtime_error{"Snapshot body IDs do not match the loaded map"};
        }
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const auto& pose = actors[i].vehicle;
            const auto& participant = actors[i].participant;
            if (participant && (!pose || participant->team >= teamColors.size())) {
                throw std::runtime_error{"Invalid team vehicle in the live scene"};
            }
            for (const auto& part : bindings_[i].parts) {
                if (partsMesh || !pose || !compatiblePart(part.binding.role, pose->kind)) {
                    throw std::runtime_error{"Vehicle part does not match the authoritative drive layout"};
                }
            }
        }
        instances.resize(baseCount_);
        trails_.resize(lineup ? actors.size() : 0);
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const auto& actor = actors[i];
            const auto& binding = bindings_[i];
            auto& box = boxes[binding.box];
            const game::Skin* skin = nullptr;
            if (lineup) {
                const auto profile = lineup->vehicles.find(box.id);
                if (profile != lineup->vehicles.end()) skin = &profile->second.skin;
                trails_[i].bind(actor, skin);
            }
            const auto paint = hullPaint(actor, skin);
            const bool disabled = actor.participant && !actor.participant->health;
            const auto life = actor.participant ? std::optional{actor.participant->life} : std::nullopt;
            if (binding.mesh) {
                instances[*binding.mesh].albedoTint = paint;
                instances[*binding.mesh].worldFromModel = posedMesh(binding.initial, binding.originalBox, actor);
                if (actor.vehicle && partsMesh) {
                    const bool simpleHull = instances[*binding.mesh].meshIndex == *partsMesh;
                    VehicleVisual{instances, *partsMesh}.append(actor, *actor.vehicle, simpleHull);
                }
            }
            for (const auto& part : binding.parts) {
                auto& history = partHistory_[part.index];
                if (history.life != life) {
                    history = {{}, life};
                }
                const auto motion = partMotion(part.binding, *actor.vehicle, history.rotation);
                // Keep the top in team colours even when the hull wears a custom skin.
                instances[part.mesh].albedoTint = part.binding.role == PartRole::top ? vehiclePaint(actor.participant)
                    : disabled || part.binding.role == PartRole::fixed ? paint : TeamColor{};
                instances[part.mesh].worldFromModel = posedMesh(part.initial, binding.originalBox, actor, motion);
            }
            box.center = actor.position;
            box.rotation = actor.rotation;
        }
    }

    // Borrow the original batch when there are no trails. Destruction always
    // has priority, and cosmetic geometry uses only spare particle vertices.
    [[nodiscard]] std::span<const rendering::DebugVertex> withTrails(
        std::span<const rendering::DebugVertex> burst, std::span<const network::Actor> actors,
        core::MonotonicClock::time_point now, rendering::QualitySettings quality, const std::array<float, 16>& view)
    {
        if (trails_.empty()) return burst;
        if (actors.size() != trails_.size()) throw std::invalid_argument{"Unexpected trail roster"};
        const auto budget = std::min<std::size_t>(rendering::maxEffectVertices, quality.particleLimit * 6u);
        if (burst.size() >= budget) return burst;
        combined_.clear();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            trails_[i].append(combined_, actors[i], now, budget - burst.size(), view);
        }
        if (combined_.empty()) return burst;
        combined_.insert(combined_.end(), burst.begin(), burst.end());
        return combined_;
    }

private:
    struct Part {
        std::size_t mesh;
        world::AffineMatrix initial;
        PartBinding binding;
        std::size_t index;
    };

    struct Binding {
        network::NetworkId id;
        std::size_t box;
        std::optional<std::size_t> mesh;
        serialization::StaticBox originalBox;
        world::AffineMatrix initial;
        std::vector<Part> parts;
    };
    struct PartHistory {
        WheelRotation rotation;
        std::optional<std::uint16_t> life;
    };
    std::vector<Binding> bindings_;
    std::vector<PartHistory> partHistory_;
    std::vector<MovementTrail> trails_;
    std::vector<rendering::DebugVertex> combined_;
    std::size_t baseCount_{};
};

} // namespace kinetik::sandbox
