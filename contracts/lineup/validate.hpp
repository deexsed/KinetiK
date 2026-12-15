#pragma once

#include <kinetik/core/label.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/strict_json.hpp>
#include <session_limits.hpp>

#include <array>
#include <charconv>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>

namespace kinetik::contracts {

// The data contract is independent of the game's physics and effect types.
struct LineupProfile {
    enum class Operation { add, multiply, replace };
    enum class Trail { none, spark, dust };

    std::string name;
    bool wheeled;
    int speed;
    bool guard;
    unsigned power;
    int cooldown;
    int reach;
    Operation operation;
    int value;
    std::uint8_t priority;
    int duration;
    bool removeOnDeath;
    std::array<unsigned, 3> paint;
    Trail trail;
};

namespace lineup_detail {

using serialization::detail::Json;
using serialization::detail::requireFields;

inline int number(const Json& object, const char* field, int low, int high)
{
    const auto& value = object.at(field);
    if (value.is_number_integer()) {
        // Check before narrowing, including UINT64_MAX.
        if (value.is_number_unsigned()) {
            const auto n = value.get<std::uint64_t>();
            if (n <= static_cast<unsigned>(high) && static_cast<int>(n) >= low) return static_cast<int>(n);
        } else {
            const auto n = value.get<std::int64_t>();
            if (n >= low && n <= high) return static_cast<int>(n);
        }
    }
    throw std::invalid_argument{std::string{"Invalid integer: "} + field};
}

template<class T>
T choice(const Json& object, const char* field, std::initializer_list<std::pair<std::string_view, T>> choices)
{
    const auto& value = object.at(field).get_ref<const std::string&>();
    for (const auto& [name, option] : choices) {
        if (value == name) return option;
    }
    throw std::invalid_argument{std::string{"Invalid choice: "} + field};
}

inline std::array<unsigned, 3> paint(const Json& skin)
{
    const auto& hex = skin.at("paint").get_ref<const std::string&>();
    if (hex.size() != 7 || hex.front() != '#') throw std::invalid_argument{"Expected #RRGGBB paint"};
    const char* cursor = hex.data() + 1;
    std::array<unsigned, 3> result{};
    for (auto& channel : result) {
        const auto [end, error] = std::from_chars(cursor, cursor + 2, channel, 16);
        if (error != std::errc{} || end != cursor + 2) throw std::invalid_argument{"Invalid paint channel"};
        cursor = end;
    }
    return result;
}

inline LineupProfile profile(const Json& vehicle)
{
    using Op = LineupProfile::Operation;
    using Trail = LineupProfile::Trail;
    const auto& name = vehicle.at("name").get_ref<const std::string&>();
    if (!core::validLabel(name, 64) || name.find_first_not_of(' ') == std::string::npos) {
        throw std::invalid_argument{"Invalid vehicle name (1..64 UTF-8 bytes)"};
    }
    const auto& weapon = vehicle.at("weapon");
    const auto& gear = vehicle.at("equipment");
    const auto& skin = vehicle.at("skin");
    requireFields(weapon, {"kind", "power", "cooldown", "reach"}, "weapon");
    requireFields(gear, {"operation", "value", "priority", "duration", "removal"}, "equipment");
    requireFields(skin, {"paint", "trail"}, "skin");
    const auto op = choice<Op>(gear, "operation", {{"add", Op::add}, {"multiply", Op::multiply}, {"override", Op::replace}});
    return {
        name,
        choice<bool>(vehicle, "drive", {{"tracked", false}, {"wheeled", true}}),
        number(vehicle, "speed", 4, 24),
        choice<bool>(weapon, "kind", {{"pulse", false}, {"guard", true}}),
        static_cast<unsigned>(number(weapon, "power", 1, 100)),
        number(weapon, "cooldown", 5, 180),
        number(weapon, "reach", 4, 40),
        op,
        number(gear, "value", op == Op::add ? -99 : 1, op == Op::multiply ? 200 : 100),
        static_cast<std::uint8_t>(number(gear, "priority", 0, 255)),
        number(gear, "duration", 0, 3600),
        choice<bool>(gear, "removal", {{"manual", false}, {"onDeath", true}}),
        paint(skin),
        choice<Trail>(skin, "trail", {{"none", Trail::none}, {"spark", Trail::spark}, {"dust", Trail::dust}})
    };
}

} // namespace lineup_detail

// Run on a strictly parsed document. Throws invalid_argument on any schema
// violation. Dynamic body and map bindings are checked when loading the map.
inline std::map<core::Uuid, LineupProfile> validateLineup(const nlohmann::json& json) try
{
    using serialization::detail::requireFields;
    requireFields(json, {"version", "vehicles"}, "lineup");
    lineup_detail::number(json, "version", 1, 1);
    const auto& vehicles = json.at("vehicles");
    if (!vehicles.is_array() || vehicles.size() < 2 || vehicles.size() > maxSeats) {
        throw std::invalid_argument{"Invalid vehicle profile count"};
    }
    std::map<core::Uuid, LineupProfile> profiles;
    for (const auto& v : vehicles) {
        requireFields(v, {"entity", "name", "drive", "speed", "weapon", "equipment", "skin"}, "vehicle");
        const auto id = core::parseUuid(v.at("entity").get_ref<const std::string&>());
        if (!profiles.emplace(id, lineup_detail::profile(v)).second) throw std::invalid_argument{"Duplicate lineup entity"};
    }
    return profiles;
} catch (const nlohmann::json::exception&) {
    throw std::invalid_argument{"Invalid lineup field type"};
} catch (const std::runtime_error& error) {
    throw std::invalid_argument{error.what()};
}

} // namespace kinetik::contracts
