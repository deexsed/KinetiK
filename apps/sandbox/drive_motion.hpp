#pragma once

#include "box_probe.hpp"
#include "track_path.hpp"
#include "vehicle_parts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>

namespace kinetik::sandbox {

// The packet supplies mean suspension travel. Reconstruct only the deviations
// at individual mounts against visible KCOL surfaces, in the actor frame.
// These offsets never feed forces or positions back into the simulation.
struct SupportTravel {
    physics::VehicleTuning tuning;
    std::array<std::array<float, 4>, 2> offsets{};

    explicit SupportTravel(const network::VehiclePose& pose) : tuning(physics::vehicleTuning(pose.kind))
    {
        if (pose.kind == physics::VehicleKind::wheeled) tuning.axles = std::clamp(pose.axles, 2u, 4u);
    }

    void probe(const network::Actor& actor, std::span<const serialization::StaticBox> boxes,
               std::span<const std::size_t> surfaces)
    {
        const float reach = tuning.suspensionMaxLength + tuning.wheelRadius;
        const auto ray = rendering::rotateOffset(actor.rotation, std::array{0., -double(reach), 0.});
        std::array<std::array<float, 3>, 8> mounts{};
        const unsigned count = 2 * tuning.axles;
        for (unsigned i = 0; i < count; ++i) {
            const auto p = rendering::rotateOffset(actor.rotation, std::array{
                i % 2 ? tuning.trackHalfWidth : -tuning.trackHalfWidth, tuning.suspensionMountY,
                physics::axlePositionZ(tuning, i / 2)});
            for (unsigned a = 0; a < 3; ++a) mounts[i][a] = static_cast<float>(actor.position[a] + p[a]);
        }
        std::array<float, 8> compression{};
        for (const auto index : surfaces) {
            const auto& box = boxes[index];
            // Broad phase in box space, including pitched and banked roads.
            const auto& [x, y, z, w] = box.rotation;
            const auto delta = rendering::rotateOffset(std::array{-x,-y,-z,w}, std::array{
                actor.position[0]-box.center[0], actor.position[1]-box.center[1], actor.position[2]-box.center[2]});
            if (std::abs(delta[0]) > box.halfExtents[0]+2 || std::abs(delta[1]) > box.halfExtents[1]+2 ||
                std::abs(delta[2]) > box.halfExtents[2]+2) continue;
            for (unsigned i = 0; i < count; ++i) {
                const auto hit = boxEntry(box, mounts[i], ray);
                if (hit && *hit > 0) {
                    const auto travel = std::min(reach * (1 - static_cast<float>(*hit)),
                                                 tuning.suspensionMaxLength - tuning.suspensionMinLength);
                    compression[i] = std::max(compression[i], travel);
                }
            }
        }
        float mean = 0;
        for (unsigned i = 0; i < count; ++i) mean += compression[i] / static_cast<float>(count);
        for (unsigned i = 0; i < count; ++i) offsets[i%2][i/2] = compression[i] - mean;
    }

    [[nodiscard]] float lift(bool right, double z, float mean) const noexcept
    {
        const double coordinate = std::clamp(z/tuning.wheelbase + .5, 0., 1.) * (tuning.axles - 1);
        const auto i = std::min(static_cast<unsigned>(coordinate), tuning.axles - 2);
        const auto& side = offsets[right];
        const auto shift = std::lerp(side[i], side[i+1], static_cast<float>(coordinate - i));
        return std::clamp(mean + shift, .42F - tuning.suspensionMaxLength, .42F - tuning.suspensionMinLength);
    }
};

struct ShoeLoop {
    unsigned count;
    double base;
    double radius;
    double pitch;

    // Match the integer numbers of straight and curved pitches in btr_chassis.py.
    explicit ShoeLoop(PartRole role, double scale)
    {
        const bool heavy = role == PartRole::leftCrawler || role == PartRole::rightCrawler;
        const unsigned run = heavy ? 25 : 23;
        const unsigned bend = heavy ? 8 : 7;
        count = 2*(run + bend);
        base = scale * (heavy ? 2.50 : 2.38);
        pitch = base / run;
        radius = pitch * bend / std::numbers::pi;
    }

    [[nodiscard]] PartMotion shoe(unsigned i, double phase, const SupportTravel& travel, bool right,
                                  float mean) const noexcept
    {
        const auto point = trackPoint(base, radius, (i + phase) * pitch);
        const double z = std::clamp(point.z, -base/2, base/2);
        const float lift = travel.lift(right, z, mean);
        const double slope = (travel.lift(right, z + pitch/2, mean) -
                              travel.lift(right, z - pitch/2, mean)) / pitch;
        const double angle = .5 * (point.pitch - std::atan(slope));
        return {{static_cast<float>(std::sin(angle)), 0, 0, static_cast<float>(std::cos(angle))},
                lift + static_cast<float>(point.y + radius), static_cast<float>(point.z + base/2)};
    }
};

} // namespace kinetik::sandbox
