#pragma once

#include "basalt_visual.hpp"
#include "drive_motion.hpp"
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
                local[2] += motion->longitudinal;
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
        surfaces_.clear();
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
                surfaces_.push_back(i);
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
        if (std::ranges::any_of(parts, [](const PartBinding& part) { return hullLevel(part.role) != 0; })) {
            hulls_.resize(bindings_.size());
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
                const auto role = part.binding.role;
                const bool tandem = role == PartRole::leftTandem || role == PartRole::rightTandem;
                const bool middle = role == PartRole::leftMiddle || role == PartRole::rightMiddle;
                if (partsMesh || !pose || !compatiblePart(role, pose->kind) ||
                    (middle && pose->axles != 3) || (tandem && pose->axles != 4)) {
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
            std::optional<SupportTravel> suspension;
            if (actor.vehicle && !binding.parts.empty()) {
                suspension.emplace(*actor.vehicle);
                suspension->probe(actor, boxes, surfaces_);
            }
            for (const auto& part : binding.parts) {
                auto& history = partHistory_[part.index];
                if (history.life != life) {
                    history = {{}, life};
                }
                auto motion = partMotion(part.binding, *actor.vehicle, history.rotation);
                // Keep the top in team colours even when the hull wears a custom skin.
                instances[part.mesh].albedoTint = part.binding.role == PartRole::top ? vehiclePaint(actor.participant)
                    : disabled || part.binding.role == PartRole::fixed ? paint : TeamColor{};
                const auto role = part.binding.role;
                if (linkRole(role)) {
                    const auto& m = part.initial;
                    const ShoeLoop loop{role, std::hypot(m[8], m[9], m[10])};
                    const bool right = rightDrive(role);
                    const auto& pose = *actor.vehicle;
                    const float source = right ? pose.rightWheelAngle : pose.wheelAngle;
                    // One full phase turn moves one pitch. Wrapping just permutes identical shoes.
                    const auto ratio = 2 * std::numbers::pi * suspension->tuning.wheelRadius / loop.pitch;
                    const auto angle = history.rotation.sample(source, static_cast<float>(ratio));
                    const double turns = angle / (2 * std::numbers::pi);
                    const double phase = turns - std::floor(turns);
                    auto shoe = instances[part.mesh];
                    for (unsigned j = 0; j < loop.count; ++j) {
                        const auto offset = loop.shoe(j, phase, *suspension, right, motion.lift);
                        shoe.worldFromModel = posedMesh(m, binding.originalBox, actor, offset);
                        if (j == 0) instances[part.mesh] = shoe;
                        else instances.push_back(shoe);
                    }
                    continue;
                }
                if (part.binding.radius > 0) {
                    const auto& [x, y, z, w] = binding.originalBox.rotation;
                    const auto& p = binding.originalBox.center;
                    const auto local = rendering::rotateOffset(std::array{-x,-y,-z,w}, std::array{
                        part.initial[12]-p[0], part.initial[13]-p[1], part.initial[14]-p[2]});
                    motion.lift = suspension->lift(rightDrive(role), local[2], motion.lift);
                }
                instances[part.mesh].worldFromModel = posedMesh(part.initial, binding.originalBox, actor, motion);
            }
            box.center = actor.position;
            box.rotation = actor.rotation;
        }
    }

    // Select one silhouette after the vehicle camera has acquired the current pose.
    // Keep KMAP instance order intact for pose interpolation and the next frame.
    std::span<const rendering::SolidMeshInstance> present(std::span<const network::Actor> actors,
        core::MonotonicClock::time_point now, rendering::QualitySettings quality,
        const std::array<float, 16>& view, float width, float height,
        HullSurface finish = HullSurface::clean)
    {
        if (hulls_.empty()) return instances;
        if (actors.size() != hulls_.size()) throw std::invalid_argument{"Unexpected hull roster"};
        hidden_.assign(instances.size(), false);
        for (std::size_t i = 0; i < bindings_.size(); ++i) {
            const auto& binding = bindings_[i];
            if (!std::ranges::any_of(binding.parts, [](const Part& p) { return hullLevel(p.binding.role); })) continue;
            const auto& actor = actors[i];
            const auto main = binding.mesh.value();
            const auto& basis = instances[main].worldFromModel;
            const float fit = static_cast<float>(std::hypot(basis[8], basis[9], basis[10]) / 3.35);
            const auto position = rendering::rotateOffset(actor.rotation,
                std::array{0.f, .34f * fit - binding.originalBox.center[1], 0.f});
            world::AffineMatrix pose{};
            pose[15] = 1;
            for (unsigned column = 0; column < 3; ++column) {
                std::array<float, 3> axis{};
                axis[column] = fit;
                const auto rotated = rendering::rotateOffset(actor.rotation, axis);
                for (unsigned j = 0; j < 3; ++j) pose[4*column + j] = rotated[j];
                pose[12 + column] = actor.position[column] + position[column];
            }
            std::array<float, 16> clip{};
            for (unsigned j = 0; j < clip.size(); ++j) {
                for (unsigned k = 0; k < 4; ++k) {
                    clip[j] += view[j%4 + 4*k] * static_cast<float>(pose[j/4*4 + k]);
                }
            }
            const float pixels = rendering::projectedPixels({-1.1f,-.182f,-1.675f}, {1.1f,.91f,1.675f},
                                                            clip, width, height);
            auto& hull = hulls_[i];
            if (!hull) hull.emplace();
            hull->update(actor, now, fit, pixels, quality.fullDetailPixels, finish,
                {static_cast<float>(pose[12]), static_cast<float>(pose[13]), static_cast<float>(pose[14])});
            hidden_[main] = hull->level() != 0;
            auto& body = instances[main];
            body.surfaceState = hull->surface();
            body.worldFromModel = posedMesh(binding.initial, binding.originalBox, actor,
                                            PartMotion{.lift = hull->lift()});
            for (const auto& part : binding.parts) {
                const auto role = part.binding.role;
                auto& instance = instances[part.mesh];
                if (const auto level = hullLevel(role)) {
                    hidden_[part.mesh] = hull->level() != level;
                    instance.albedoTint = body.albedoTint;
                    instance.surfaceState = body.surfaceState;
                    instance.worldFromModel = pose;
                } else if (fanRole(role)) {
                    hidden_[part.mesh] = hidden_[main];
                    const auto half = hull->angle() * (role == PartRole::fanLeft ? -.5f : .5f);
                    const PartMotion motion{{0, std::sin(half), 0, std::cos(half)}, hull->lift()};
                    instance.worldFromModel = posedMesh(part.initial, binding.originalBox, actor, motion);
                }
            }
        }
        visible_.clear();
        for (std::size_t i = 0; i < instances.size(); ++i) {
            if (!hidden_[i]) visible_.push_back(instances[i]);
        }
        return visible_;
    }

    // Borrow the original batch when there are no trails. Destruction always
    // has priority, and cosmetic geometry uses only spare particle vertices.
    [[nodiscard]] std::span<const rendering::DebugVertex> withTrails(
        std::span<const rendering::DebugVertex> burst, std::span<const network::Actor> actors,
        core::MonotonicClock::time_point now, rendering::QualitySettings quality, const std::array<float, 16>& view)
    {
        if (trails_.empty() && hulls_.empty()) return burst;
        if (!trails_.empty() && actors.size() != trails_.size()) throw std::invalid_argument{"Unexpected trail roster"};
        const auto budget = std::min<std::size_t>(rendering::maxEffectVertices, quality.particleLimit * 6u);
        if (burst.size() >= budget) return burst;
        combined_.clear();
        for (const auto& hull : hulls_) {
            if (hull) hull->append(combined_, budget - burst.size(), view);
        }
        for (std::size_t i = 0; i < trails_.size(); ++i) {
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
    std::vector<std::size_t> surfaces_;
    std::vector<MovementTrail> trails_;
    std::vector<std::optional<BasaltVisual>> hulls_;
    std::vector<bool> hidden_;
    std::vector<rendering::SolidMeshInstance> visible_;
    std::vector<rendering::DebugVertex> combined_;
    std::size_t baseCount_{};
};

} // namespace kinetik::sandbox
