#pragma once

#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/map_package.hpp>

// Runs on the caller thread until a termination signal. The caller retains
// ownership of the validated package, collision table and authoritative world.
void serve(const char* endpoint, const kinetik::serialization::MapPackage& map,
           const kinetik::serialization::CollisionAsset& collision, kinetik::physics::SimulationWorld& simulation);
