#pragma once

#include <kinetik/game/effects.hpp>
#include <kinetik/game/pulse.hpp>
#include <kinetik/game/team_deathmatch.hpp>
#include <kinetik/physics/vehicle.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace kinetik::game {

inline constexpr std::size_t maxLineupBytes = 64 * 1024;
inline constexpr std::uint32_t equipmentSource = 2;
inline constexpr std::uint32_t guardSource = 3;

enum class WeaponKind { pulse, guard };
enum class Trail { none, spark, dust };

struct Weapon {
    WeaponKind kind{WeaponKind::pulse};
    unsigned power{Pulse::damage};
    core::SimulationTicks cooldown{Pulse::interval};
    float reach{Pulse::range};

    // Server only, after the map query has identified the first contact.
    [[nodiscard]] bool contact(TeamDeathmatch& match, SeatId source, SeatId target) const noexcept;
};

struct Skin {
    std::array<float, 3> paint{}; // Linear RGB
    Trail trail{};
};

struct VehicleProfile {
    std::string name;
    physics::VehicleTuning tuning;
    Weapon weapon;
    Effect equipment;
    Skin skin;

    [[nodiscard]] std::string_view role() const noexcept
    {
        if (weapon.kind == WeaponKind::guard) return "Support";
        return tuning.maxSpeed >= 15.f ? "Scout" : "Defender";
    }
};

struct Lineup {
    std::map<core::Uuid, VehicleProfile> vehicles;
    serialization::Revision sessionRevision{};

    // Network IDs are one-based indices in the validated map. Zero is an observer.
    [[nodiscard]] const VehicleProfile& driver(const serialization::MapPackage& map, std::uint32_t seat) const;
};

// UTF-8 authoring boundary. Strict schema, duplicate keys rejected. Invalid
// documents and file errors throw std::invalid_argument before publishing data.
[[nodiscard]] std::string normalizeLineup(std::string_view utf8);
[[nodiscard]] std::string defaultLineup();
// Same bounded validation for an authenticated matchmaking response.
[[nodiscard]] Lineup parseLineup(std::string_view utf8, const serialization::MapPackage& map);
[[nodiscard]] Lineup loadLineup(const std::filesystem::path& path, const serialization::MapPackage& map);

} // namespace kinetik::game
