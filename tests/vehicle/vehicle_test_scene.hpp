#pragma once

#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/physics/vehicle.hpp>

#include <array>
#include <cmath>
#include <stdexcept>

namespace kinetik::physics::test {

using namespace kinetik::world;
using kinetik::core::Uuid;
using Position = std::array<float, 3>;

inline constexpr BoxHalfExtents chassisExtents{0.78f, 0.26f, 1.5f};
inline constexpr Uuid floorId{std::byte{1}};
inline constexpr Uuid wallId{std::byte{2}};
inline constexpr Uuid trackedId{std::byte{3}};
inline constexpr Uuid wheeledId{std::byte{4}};
inline constexpr auto tracked = vehicleTuning(VehicleKind::tracked);
inline constexpr auto wheeled = vehicleTuning(VehicleKind::wheeled);

inline void require(bool ok, const char* message)
{
    if (!ok) {
        throw std::runtime_error{message};
    }
}

inline EntityHandle box(World& source, Uuid id, Position center, BoxHalfExtents extents, RigidBody body)
{
    const auto entity = source.create(id).value();
    source.setLocalTransform(entity, {.position = center}).value();
    source.setBoxCollider(entity, extents).value();
    source.setRigidBody(entity, body).value();
    return entity;
}

inline void ground(World& source, SurfaceProfile profile = SurfaceProfile::asphalt)
{
    box(source, floorId, {0, -0.5f, 0}, {100, 0.5f, 150}, {.friction = surfaceFriction(profile)});
}

inline void chassis(World& source, Uuid id, VehicleKind kind, float x = 0)
{
    const float mass = kind == VehicleKind::tracked ? 2400.0f : 1250.0f;
    box(source, id, {x, 0.88f, 0}, chassisExtents,
        {.motion = MotionType::dynamic, .massKg = mass, .continuous = true});
}

inline LocalTransform pose(const SimulationWorld& simulation, Uuid id)
{
    const auto& world = simulation.world();
    return world.localTransform(world.find(id).value()).value().value();
}

inline float heading(const LocalTransform& transform)
{
    const auto& [x, y, z, w] = transform.rotation;
    return std::atan2(-2.0f * (x * z + y * w), 1.0f - 2.0f * (x * x + y * y));
}

inline void drive(SimulationWorld& simulation, Uuid id, VehicleControl input, unsigned ticks)
{
    for (unsigned tick = 0; tick < ticks; ++tick) {
        require(simulation.controlVehicle(id, input), "Valid control was rejected");
        simulation.step();
    }
}

} // namespace kinetik::physics::test
