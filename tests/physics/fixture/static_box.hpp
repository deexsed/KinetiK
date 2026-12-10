#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include <kinetik/serialization/collision_asset.hpp>

#include <stdexcept>

namespace kinetik::test {

// Adds a validated static body to the caller's world. The caller retains its BodyID.
inline JPH::BodyID addStaticBox(JPH::BodyInterface& bodies, const serialization::StaticBox& box,
                               JPH::ObjectLayer layer)
{
    serialization::validateStaticBox(box);
    const auto& [x, y, z] = box.center;
    const auto& [hx, hy, hz] = box.halfExtents;
    const auto& [qx, qy, qz, qw] = box.rotation;
    const JPH::BodyCreationSettings settings{new JPH::BoxShape{{hx, hy, hz}}, {x, y, z},
                                            {qx, qy, qz, qw}, JPH::EMotionType::Static, layer};
    const auto id = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) {
        throw std::runtime_error{"Jolt could not create static box " + serialization::uuidString(box.id)};
    }
    return id;
}

} // namespace kinetik::test
