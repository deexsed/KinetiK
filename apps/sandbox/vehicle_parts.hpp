#pragma once

#include <kinetik/network/protocol.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/serialization/map_package.hpp>
#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace kinetik::sandbox {

enum class PartRole { fixed, top, left, right, leftFront, rightFront, leftRear, rightRear, leftRoller, rightRoller };

struct PartRequest {
    core::Uuid part;
    core::Uuid chassis;
    PartRole role;
};

[[nodiscard]] inline PartRequest parsePart(std::string_view text)
{
    using enum PartRole;
    constexpr std::pair<std::string_view, PartRole> names[]{
        {"fixed", fixed}, {"top", top}, {"left", left}, {"right", right},
        {"left-front", leftFront}, {"right-front", rightFront}, {"left-rear", leftRear}, {"right-rear", rightRear},
        {"left-roller", leftRoller}, {"right-roller", rightRoller}
    };
    if (text.size() <= 74 || text[36] != ':' || text[73] != ':') {
        throw std::invalid_argument{"--part expects <instance-uuid>:<chassis-uuid>:<role>"};
    }
    for (const auto& [name, role] : names) {
        if (text.substr(74) == name) {
            return {core::parseUuid(text.substr(0, 36)), core::parseUuid(text.substr(37, 36)), role};
        }
    }
    throw std::invalid_argument{"Unknown --part role"};
}

// Immutable indices into the validated KMAP tables, independent of which
// instances remain visible after a change in destruction state.
struct PartBinding {
    std::size_t instance;
    std::size_t body;
    PartRole role;
    float radius;
};

// The axle is chassis X through the imported pivot. Project the signed,
// scaled model basis once, ignoring both translation and wheel width.
[[nodiscard]] inline float rollingRadius(const serialization::Mesh& mesh, const world::AffineMatrix& transform,
                                         const serialization::StaticBox& chassis)
{
    const auto& [x, y, z, w] = chassis.rotation;
    std::array<std::array<double, 3>, 3> basis;
    for (std::size_t i = 0; i < basis.size(); ++i) {
        const auto offset = 4 * i;
        basis[i] = rendering::rotateOffset({-x, -y, -z, w},
            std::array{transform[offset], transform[offset + 1], transform[offset + 2]});
    }
    double squared = 0;
    for (const auto index : mesh.indices) {
        const auto& p = mesh.vertices.at(index).position;
        const auto axis = [&](std::size_t row) {
            return basis[0][row] * p[0] + basis[1][row] * p[1] + basis[2][row] * p[2];
        };
        const double dy = axis(1), dz = axis(2);
        squared = std::max(squared, dy * dy + dz * dz);
    }
    const auto radius = static_cast<float>(std::sqrt(squared));
    if (!std::isfinite(radius) || radius < 1e-6F) {
        throw std::invalid_argument{"Vehicle part has no usable rolling radius"};
    }
    return radius;
}

[[nodiscard]] inline std::vector<PartBinding> resolveParts(const serialization::MapPackage& map,
                                                           std::span<const PartRequest> requests,
                                                           std::span<const serialization::StaticBox> boxes,
                                                           std::span<const serialization::Mesh> meshes)
{
    using enum PartRole;
    if (boxes.size() != map.bodies.size() || meshes.size() != map.meshes.size()) {
        throw std::invalid_argument{"Vehicle resources do not match the map"};
    }
    std::vector<PartBinding> bindings;
    std::set<core::Uuid> assigned;
    std::set<std::pair<core::Uuid, PartRole>> slots;
    for (const auto& request : requests) {
        const auto& [part, chassis, role] = request;
        const auto mesh = std::ranges::lower_bound(map.instances, part, {}, &serialization::MapInstance::entityId);
        if (mesh == map.instances.end() || mesh->entityId != part ||
            std::ranges::binary_search(map.bodies, part, {}, &serialization::MapBody::entityId)) {
            throw std::invalid_argument{"--part requires a mesh instance without a physics body"};
        }
        const auto body = std::ranges::lower_bound(map.bodies, chassis, {}, &serialization::MapBody::entityId);
        if (body == map.bodies.end() || body->entityId != chassis || body->motion != world::MotionType::dynamic ||
            !std::ranges::binary_search(map.instances, chassis, {}, &serialization::MapInstance::entityId)) {
            throw std::invalid_argument{"--part requires a dynamic chassis with a mesh"};
        }
        if (!assigned.insert(part).second) {
            throw std::invalid_argument{"An instance can belong to only one vehicle part"};
        }
        const bool multiple = role == fixed || role == leftRoller || role == rightRoller ||
                              role == leftRear || role == rightRear;
        if (!multiple && !slots.emplace(chassis, role).second) {
            throw std::invalid_argument{"Duplicate vehicle part role on the same chassis"};
        }
        const auto owner = static_cast<std::size_t>(body - map.bodies.begin());
        float radius = 0;
        if (role != fixed && role != top && role != left && role != right) {
            const auto asset = std::ranges::lower_bound(map.meshes, mesh->assetId, {}, &serialization::MapMesh::assetId);
            if (asset == map.meshes.end() || asset->assetId != mesh->assetId) {
                throw std::invalid_argument{"Missing rolling part mesh"};
            }
            const auto index = static_cast<std::size_t>(asset - map.meshes.begin());
            radius = rollingRadius(meshes[index], mesh->worldFromModel, boxes[owner]);
        }
        bindings.push_back({static_cast<std::size_t>(mesh - map.instances.begin()), owner, role, radius});
    }
    return bindings;
}

[[nodiscard]] inline bool compatiblePart(PartRole role, physics::VehicleKind kind) noexcept
{
    using enum PartRole;
    switch (role) {
    case fixed:
    case top: return true;
    case left:
    case right:
    case leftRoller:
    case rightRoller: return kind == physics::VehicleKind::tracked;
    case leftFront:
    case rightFront:
    case leftRear:
    case rightRear: return kind == physics::VehicleKind::wheeled;
    }
    return false;
}

struct PartMotion {
    std::array<float, 4> rotation{0, 0, 0, 1};
    float lift{};
};

// Scale the shortest signed travel, not the absolute wrapped network angle.
// Non-integral ratios otherwise jump whenever the source crosses +/- pi.
struct WheelRotation {
    float previous{};
    float angle{};

    float sample(float source, float ratio) noexcept
    {
        const float delta = physics::wrapVehicleAngle(source - previous);
        previous = source;
        angle = physics::wrapVehicleAngle(angle + delta * ratio);
        return angle;
    }
};

// The original pivot is the imported model origin. Articulation uses the
// chassis axes, even for a mirrored mesh or a pre-rotated right wheel.
[[nodiscard]] inline PartMotion partMotion(const PartBinding& part, const network::VehiclePose& pose,
                                           WheelRotation& rotation)
{
    using enum PartRole;
    const auto role = part.role;
    if (role == fixed) {
        return {};
    }
    const auto tuning = physics::vehicleTuning(pose.kind);
    const bool front = role == leftFront || role == rightFront;
    const bool rightSide = role == rightFront || role == rightRear || role == rightRoller;
    const float yaw = role == top ? pose.turretYaw : front ? pose.steering * tuning.maxSteerAngle : 0;
    const float spin = part.radius > 0
        ? rotation.sample(rightSide ? pose.rightWheelAngle : pose.wheelAngle, tuning.wheelRadius / part.radius) : 0;
    // Rotation about -Y after wheel roll about -X. The authoring pose has
    // a 0.42 m suspension length, matching 0.88 m spawn height on flat ground.
    const float sy = std::sin(-0.5F * yaw), cy = std::cos(-0.5F * yaw);
    const float sx = std::sin(-0.5F * spin), cx = std::cos(-0.5F * spin);
    const float length = std::lerp(tuning.suspensionMaxLength, tuning.suspensionMinLength, pose.suspensionCompression);
    return {{cy * sx, sy * cx, -sy * sx, cy * cx}, role == top ? 0.0F : 0.42F - length};
}

} // namespace kinetik::sandbox
