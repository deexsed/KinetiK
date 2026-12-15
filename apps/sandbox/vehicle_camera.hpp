#pragma once

#include "network_scene.hpp"

#include <kinetik/rendering/editor_camera.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>

namespace kinetik::sandbox {

class VehicleCamera {
    using Position = std::array<float, 3>;

public:
    [[nodiscard]] std::array<double, 3> pivot() const noexcept { return camera_.pivot(); }

    // A spectator frames the active group. A driver follows the horizontal
    // heading, so suspension travel and chassis roll do not tilt the horizon.
    [[nodiscard]] bool update(std::span<const network::Actor> actors, network::NetworkId seat,
                              const NetworkScene& scene, float aspect, double seconds)
    {
        const network::Actor* target = nullptr;
        Position low{}, high{};
        unsigned count = 0;
        for (const auto& actor : actors) {
            if (!actor.vehicle || (seat && actor.id != seat)) {
                continue;
            }
            if (count++ == 0) {
                low = high = actor.position;
                target = &actor;
            } else {
                for (std::size_t i = 0; i < low.size(); ++i) {
                    low[i] = std::min(low[i], actor.position[i]);
                    high[i] = std::max(high[i], actor.position[i]);
                }
            }
        }
        if (!target) {
            follow_.reset();
            spectatorYaw_.reset();
            spectatorPitch_.reset();
            return false;
        }
        Position pivot{};
        for (std::size_t i = 0; i < pivot.size(); ++i) {
            pivot[i] = (low[i] + high[i]) / 2;
        }
        pivot[1] += 0.72F;
        if (count > 1) {
            follow_.reset();
            // Keep the initial long axis horizontal. Recomputing yaw during
            // a crossing or respawn would abruptly swap the spectator's view.
            if (!spectatorYaw_) {
                spectatorYaw_ = high[2] - low[2] > high[0] - low[0] ? std::numbers::pi / 2 : 0.0;
            }
            const rendering::SceneBox group{pivot, {2.0 + (high[0] - low[0]) * 0.5,
                                                    1.5 + (high[1] - low[1]) * 0.5,
                                                    2.0 + (high[2] - low[2]) * 0.5}};
            // A tall structure between the teams can hide the far side of
            // the action. Check the group centre as well as individual hulls.
            constexpr double normalPitch = 0.88;
            constexpr double overheadPitch = 1.5;
            (void)camera_.setOrbit(*spectatorYaw_, normalPitch, 6);
            (void)camera_.frameBox(group, aspect);
            const auto eye = camera_.eye();
            const bool covered = obstructed(scene, std::nullopt, pivot, eye) ||
                std::ranges::any_of(actors, [&](const auto& actor) {
                    return actor.vehicle && obstructed(scene, scene.boxIndex(actor.id), actor.position, eye);
                });
            const double desired = covered ? overheadPitch : normalPitch;
            const auto blend = 1.0 - std::exp(-6.0 * seconds);
            spectatorPitch_ = std::lerp(spectatorPitch_.value_or(desired), desired, blend);
            (void)camera_.setOrbit(*spectatorYaw_, *spectatorPitch_, 6);
            (void)camera_.frameBox(group, aspect);
            return true;
        }

        spectatorYaw_.reset();
        spectatorPitch_.reset();
        const auto back = rendering::rotateOffset(target->rotation, Position{0, 0, 1});
        const auto heading = std::atan2(back[0], back[2]);
        const double blend = 1.0 - std::exp(-8.0 * seconds);
        const bool destroyed = target->participant && target->participant->health == 0;
        const auto life = target->participant ? std::optional{target->participant->life} : std::nullopt;
        // A respawn retains its network ID, but the previous life no longer
        // owns the view heading or the obstacle clearance pitch.
        const bool continuous = follow_ && follow_->id == target->id && follow_->seat == seat &&
                                follow_->destroyed == destroyed && follow_->life == life;
        const double yaw = continuous
            ? follow_->yaw + blend * std::remainder(heading - follow_->yaw, 2 * std::numbers::pi)
            : heading;
        const double azimuth = yaw + 0.37;
        const double range = 6.2 / std::min(1.0, static_cast<double>(aspect));
        // Lift the sight line over nearby obstacles, relaxing gradually once
        // they move away or the authoritative segment has disappeared.
        const auto ownBox = scene.boxIndex(target->id);
        double elevation = 0.39;
        (void)camera_.frame(pivot);
        while (elevation < 1.4) {
            (void)camera_.setOrbit(azimuth, elevation, range);
            if (!obstructed(scene, ownBox, pivot, camera_.eye())) break;
            elevation += 0.10;
        }
        const auto pitch = continuous ? std::max(elevation, std::lerp(follow_->pitch, elevation, blend)) : elevation;
        follow_ = Follow{target->id, seat, yaw, pitch, destroyed, life};
        (void)camera_.setOrbit(azimuth, pitch, range);
        return true;
    }

    [[nodiscard]] std::array<float, 16> viewProjection(float aspect) const
    {
        return camera_.viewProjection(aspect);
    }

private:
    struct Follow {
        network::NetworkId id;
        network::NetworkId seat;
        double yaw;
        double pitch;
        bool destroyed;
        std::optional<std::uint16_t> life;
    };

    static bool obstructed(const NetworkScene& scene, std::optional<std::size_t> ownBox, const Position& pivot,
                           const std::array<double, 3>& eye)
    {
        const std::array ray{eye[0] - pivot[0], eye[1] - pivot[1], eye[2] - pivot[2]};
        for (const auto index : scene.visibleBoxes) {
            if (index == ownBox) {
                continue;
            }
            const auto& box = scene.boxes[index];
            const auto& [x, y, z, w] = box.rotation;
            const std::array inverse{-x, -y, -z, w};
            const Position offset{pivot[0] - box.center[0], pivot[1] - box.center[1], pivot[2] - box.center[2]};
            const auto origin = rendering::rotateOffset(inverse, offset);
            const auto direction = rendering::rotateOffset(inverse, ray);
            double enter = 0, exit = 1;
            for (std::size_t axis = 0; axis < 3 && enter <= exit; ++axis) {
                const double half = box.halfExtents[axis] + 0.12;
                if (std::abs(direction[axis]) < 1e-9) {
                    if (std::abs(origin[axis]) > half) {
                        exit = -1;
                    }
                    continue;
                }
                const double a = (-half - origin[axis]) / direction[axis];
                const double b = (half - origin[axis]) / direction[axis];
                enter = std::max(enter, std::min(a, b));
                exit = std::min(exit, std::max(a, b));
            }
            if (enter <= exit) {
                return true;
            }
        }
        return false;
    }

    rendering::EditorCamera camera_;
    std::optional<Follow> follow_;
    std::optional<double> spectatorYaw_;
    std::optional<double> spectatorPitch_;
};

} // namespace kinetik::sandbox
