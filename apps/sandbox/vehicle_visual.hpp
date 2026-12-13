#pragma once

#include "team_colors.hpp"

#include <kinetik/network/protocol.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace kinetik::sandbox {

// A single, centred, two-triangle-per-face cube bounds the work for each
// procedural part. Never replicate arbitrary hull geometry for every link.
[[nodiscard]] inline bool unitPartsMesh(const serialization::Mesh& mesh)
{
    if (mesh.indices.size() != 36 || mesh.primitives.size() != 1) {
        return false;
    }
    std::array<unsigned, 6> faces{};
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        unsigned corners{};
        for (std::size_t j = 0; j < 3; ++j) {
            const auto index = mesh.indices[i + j];
            if (index >= mesh.vertices.size()) {
                return false;
            }
            const auto& point = mesh.vertices[index].position;
            unsigned corner{};
            for (unsigned axis = 0; axis < 3; ++axis) {
                if (!(std::abs(std::abs(point[axis]) - 0.5F) < 1e-5F)) {
                    return false;
                }
                if (point[axis] > 0) {
                    corner |= 1U << axis;
                }
            }
            corners |= 1U << corner;
        }
        constexpr std::array masks{0x55U, 0xaaU, 0x33U, 0xccU, 0x0fU, 0xf0U};
        const auto face = std::ranges::find_if(masks, [=](unsigned mask) { return (corners & mask) == corners; });
        if (face == masks.end() || std::popcount(corners) != 3) {
            return false;
        }
        auto& first = faces[static_cast<std::size_t>(face - masks.begin())];
        if (first == 0) {
            first = corners;
        } else {
            // The two common vertices must be opposite corners on this face.
            const auto diagonal = first & corners;
            if (std::popcount(diagonal) != 2) {
                return false;
            }
            const auto a = static_cast<unsigned>(std::countr_zero(diagonal));
            const auto b = std::bit_width(diagonal) - 1U;
            if (std::popcount(a ^ b) != 2) {
                return false;
            }
            first = *face;
        }
    }
    return std::ranges::all_of(faces, [](unsigned face) { return std::popcount(face) == 4; });
}

// Orthonormal axes and centre in world metres. Scale belongs to the final instance only.
class VehicleVisual {
    using Vector = std::array<double, 3>;
    using Finish = world::SurfaceFinish;
    static constexpr double pi = std::numbers::pi;

    struct Frame {
        Vector x, y, z, centre;

        [[nodiscard]] Frame offset(double dx, double dy, double dz) const noexcept
        {
            auto frame = *this;
            for (std::size_t i = 0; i < 3; ++i) {
                frame.centre[i] += dx * x[i] + dy * y[i] + dz * z[i];
            }
            return frame;
        }

        [[nodiscard]] Frame pitch(double radians) const noexcept
        {
            auto frame = *this;
            turn(frame.y, frame.z, radians);
            return frame;
        }

        [[nodiscard]] Frame yaw(double radians) const noexcept
        {
            auto frame = *this;
            turn(frame.z, frame.x, radians);
            return frame;
        }

        static void turn(Vector& first, Vector& second, double angle) noexcept
        {
            const double c = std::cos(angle), s = std::sin(angle);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto a = first[i];
                first[i] = c * a + s * second[i];
                second[i] = c * second[i] - s * a;
            }
        }
    };

public:
    VehicleVisual(std::vector<rendering::SolidMeshInstance>& parts, std::size_t mesh)
        : parts_{parts}, mesh_{mesh} {}

    void append(const network::Actor& actor, const network::VehiclePose& pose, bool simpleHull)
    {
        using enum Finish;
        const auto axis = [&](Vector value) { return rendering::rotateOffset(actor.rotation, value); };
        const auto& p = actor.position;
        const Frame body{axis({1, 0, 0}), axis({0, 1, 0}), axis({0, 0, 1}), {p[0], p[1], p[2]}};
        const bool tracked = pose.kind == physics::VehicleKind::tracked;
        auto tuning = physics::vehicleTuning(pose.kind);
        if (!tracked) {
            tuning.axles = pose.axles;
        }
        const auto first = parts_.size();
        const Finish paint = tracked ? clay : chalk;
        const Finish accent = tracked ? chalk : clay;
        // Raised, asymmetric inspection pod. Its forward face and contrasting
        // stripe make yaw readable from the elevated follow camera.
        const auto pod = body.offset(0, 0.51, simpleHull ? (tracked ? -0.08 : -0.40) : 0.0).yaw(-pose.turretYaw);
        box(pod, {1.05, 0.38, 0.98}, paint);
        box(pod.offset(0, 0.03, -0.50), {0.88, 0.16, 0.08}, graphite);
        box(pod.offset(0, 0.205, -0.12), {0.18, 0.035, 0.75}, accent);
        box(pod.offset(0, 0.205, -0.39), {0.52, 0.038, 0.17}, accent);
        if (simpleHull) {
            box(body.offset(0, 0.30, 0), {1.33, 0.095, 2.64}, graphite);
            box(body.offset(0, 0.32, -1.30).pitch(-0.36), {1.51, 0.16, 0.53}, paint);
            if (tracked) {
                box(body.offset(0, 0.405, -1.30).pitch(-0.36), {1.52, 0.035, 0.12}, accent);
                for (int i = 0; i < 4; ++i) {
                    box(body.offset(0, 0.36, 0.65 + i * 0.17), {0.99, 0.06, 0.07}, paint);
                }
            } else {
                box(body.offset(0, 0.45, 0.88), {1.40, 0.37, 0.96}, paint);
                box(body.offset(0, 0.65, 0.88), {0.32, 0.036, 0.96}, accent);
            }
        }
        const double wheelY = tuning.suspensionMountY - std::lerp(tuning.suspensionMaxLength,
            tuning.suspensionMinLength, pose.suspensionCompression);
        for (int side : {-1, 1}) {
            const double flare = simpleHull ? 0 : tracked ? 0.10 : 0.05;
            const auto mount = body.offset(side * (tuning.trackHalfWidth + flare), wheelY, 0);
            const double angle = side < 0 ? pose.wheelAngle : pose.rightWheelAngle;
            const double width = tuning.wheelWidth;
            const double radius = tuning.wheelRadius;
            if (simpleHull) {
                box(body.offset(side * tuning.trackHalfWidth, 0.05, 0), {width + 0.05, 0.10, 3.04}, paint);
                box(body.offset(side * (tuning.trackHalfWidth + width * 0.5), 0.10, 0), {0.08, 0.04, 3.04}, accent);
                box(body.offset(side * 0.55, 0, -1.52), {0.25, 0.12, 0.06}, accent);
                box(body.offset(side * 0.55, 0, 1.52), {0.22, 0.11, 0.06}, graphite);
            }
            for (unsigned axle = 0; axle < tuning.axles; ++axle) {
                const double z = physics::axlePositionZ(tuning, axle);
                const double steer = !tracked && axle == 0 ? -pose.steering * tuning.maxSteerAngle : 0;
                const auto wheel = mount.offset(0, 0, z).yaw(steer).pitch(-angle);
                box(body.offset(side * tuning.trackHalfWidth * 0.82, wheelY * 0.5, z),
                    {0.18, std::abs(wheelY), 0.16}, graphite);
                // Six intersecting rectangular diameters form a twelve-sided tyre.
                const double tyre = tracked ? radius - linkThickness : radius;
                for (int spoke = 0; spoke < 6; ++spoke) {
                    box(wheel.pitch(spoke * pi / 6),
                        {width, 2 * std::cos(pi / 12) * tyre, 2 * std::sin(pi / 12) * tyre}, graphite);
                }
                const auto hub = wheel.offset(side * (width / 2 + 0.012), 0, 0);
                box(hub, {0.032, tyre, tyre}, paint);
                box(hub.offset(side * 0.02, tyre * 0.30, 0), {0.02, tyre * 0.65, tyre * 0.25}, accent);
            }
            if (tracked) {
                belt(mount, tuning.wheelbase, radius - linkThickness / 2, width, angle);
            }
        }
        if (actor.participant) {
            const auto tint = vehiclePaint(actor.participant);
            for (auto& part : std::span{parts_}.subspan(first)) {
                if (!actor.participant->health || part.finish == paint) part.albedoTint = tint;
            }
        }
    }

private:
    void box(const Frame& frame, Vector size, Finish finish)
    {
        auto& matrix = parts_.emplace_back(rendering::SolidMeshInstance{mesh_, {}, finish}).worldFromModel;
        for (std::size_t i = 0; i < 3; ++i) {
            matrix[i] = size[0] * frame.x[i];
            matrix[4 + i] = size[1] * frame.y[i];
            matrix[8 + i] = size[2] * frame.z[i];
            matrix[12 + i] = frame.centre[i];
        }
        matrix[15] = 1;
    }

    void belt(const Frame& mount, double base, double radius, double width, double angle)
    {
        // Both straight runs and both half circles use the same arc length.
        // An integer number of pitches per revolution avoids a jump at ±pi.
        const double path = 2 * (base + pi * radius);
        constexpr int pitchesPerTurn = 10;
        const auto count = static_cast<int>(std::round(path * pitchesPerTurn / (2 * pi * radius)));
        const double pitch = path / count;
        const double phase = angle * pitchesPerTurn / (2 * pi);
        for (int i = 0; i < count; ++i) {
            const double distance = (i + (phase - std::floor(phase))) * pitch;
            const bool top = distance >= path / 2;
            const double run = top ? distance - path / 2 : distance;
            const auto origin = top ? mount.pitch(pi) : mount;
            const double bend = std::max(0.0, run - base) / radius;
            const auto link = origin.offset(0, -radius * std::cos(bend),
                                            std::min(run, base) - base / 2 + radius * std::sin(bend)).pitch(-bend);
            box(link, {width * 1.35, linkThickness, pitch * 0.91}, Finish::graphite);
        }
    }

    static constexpr double linkThickness = 0.055;
    std::vector<rendering::SolidMeshInstance>& parts_;
    std::size_t mesh_;
};

} // namespace kinetik::sandbox
