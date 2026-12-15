#pragma once

#include <kinetik/game/admission.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <filesystem>
#include <map>
#include <optional>

using VehicleAssignments = std::map<kinetik::core::Uuid, kinetik::physics::VehicleTuning>;

struct MatchRules {
    kinetik::game::MatchConfig config;
    std::optional<kinetik::game::RespawnShield> shield;
    std::optional<kinetik::game::Lineup> lineup{};
    std::optional<kinetik::game::Admission> admission{};
};

// Runs on the caller thread until a termination signal. The caller retains
// ownership of the validated package, collision table and authoritative world.
void serve(const char* endpoint, const kinetik::serialization::MapPackage& map,
           const kinetik::serialization::CollisionAsset& collision, kinetik::physics::SimulationWorld& simulation,
           const VehicleAssignments& vehicles, std::optional<MatchRules> mode,
           const std::filesystem::path& resultDatabase);
