#include <kinetik/game/lineup.hpp>

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/strict_json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <span>
#include <stdexcept>

namespace kinetik::game {
namespace {

using serialization::detail::Json;
using serialization::detail::requireFields;

int number(const Json& object, const char* field, int low, int high)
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

Skin skin(const Json& json)
{
    requireFields(json, {"paint", "trail"}, "skin");
    Skin result;
    result.trail = choice<Trail>(json, "trail", {{"none", Trail::none}, {"spark", Trail::spark}, {"dust", Trail::dust}});
    const auto& hex = json.at("paint").get_ref<const std::string&>();
    if (hex.size() != 7 || hex.front() != '#') throw std::invalid_argument{"Expected #RRGGBB paint"};
    const char* cursor = hex.data() + 1;
    for (auto& channel : result.paint) {
        unsigned value{};
        const auto [end, error] = std::from_chars(cursor, cursor + 2, value, 16);
        if (error != std::errc{} || end != cursor + 2) throw std::invalid_argument{"Invalid paint channel"};
        cursor = end;
        const float s = static_cast<float>(value) / 255.f;
        channel = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
    }
    return result;
}

Effect equipment(const Json& json)
{
    requireFields(json, {"operation", "value", "priority", "duration", "stacking", "removal"}, "equipment");
    const auto op = choice<EffectOp>(json, "operation", {{"add", EffectOp::add}, {"multiply", EffectOp::multiply},
                                                       {"override", EffectOp::overrideValue}});
    Effect effect{equipmentSource, op,
                  number(json, "value", op == EffectOp::add ? -99 : 1, op == EffectOp::multiply ? 200 : 100),
                  static_cast<std::uint8_t>(number(json, "priority", 0, 255)),
                  core::SimulationTicks{number(json, "duration", 0, 3600)},
                  choice<Stacking>(json, "stacking", {{"refresh", Stacking::refresh}, {"stack", Stacking::stack}}),
                  choice<Removal>(json, "removal", {{"manual", Removal::manual}, {"onDeath", Removal::onDeath}})};
    effect.validate();
    return effect;
}

VehicleProfile profile(const Json& json)
{
    auto name = json.at("name").get<std::string>();
    if (name.size() > 64 || !world::validEntityName(name) || name.find_first_not_of(' ') == std::string::npos) {
        throw std::invalid_argument{"Invalid vehicle name (1..64 UTF-8 bytes)"};
    }
    using enum physics::VehicleKind;
    auto tuning = physics::vehicleTuning(choice<physics::VehicleKind>(json, "drive", {{"tracked", tracked}, {"wheeled", wheeled}}));
    tuning.maxSpeed = static_cast<float>(number(json, "speed", 4, 24));
    const auto& w = json.at("weapon");
    requireFields(w, {"kind", "power", "cooldown", "reach"}, "weapon");
    Weapon weapon{choice<WeaponKind>(w, "kind", {{"pulse", WeaponKind::pulse}, {"guard", WeaponKind::guard}}),
                  static_cast<unsigned>(number(w, "power", 1, 100)), core::SimulationTicks{number(w, "cooldown", 5, 180)},
                  static_cast<float>(number(w, "reach", 4, 40))};
    return {std::move(name), tuning, weapon, equipment(json.at("equipment")), skin(json.at("skin"))};
}

std::string parse(std::string_view text, Lineup& lineup) try
{
    if (text.empty() || text.size() > maxLineupBytes) throw std::invalid_argument{"Invalid lineup size"};
    const auto json = serialization::detail::parseDocument(std::as_bytes(std::span{text}), "lineup");
    requireFields(json, {"version", "vehicles"}, "lineup");
    number(json, "version", 1, 1);
    const auto& vehicles = json.at("vehicles");
    if (!vehicles.is_array() || vehicles.size() < 2 || vehicles.size() > 16) {
        throw std::invalid_argument{"Expected 2..16 vehicle profiles"};
    }
    for (const auto& v : vehicles) {
        requireFields(v, {"entity", "name", "drive", "speed", "weapon", "equipment", "skin"}, "vehicle");
        const auto id = core::parseUuid(v.at("entity").get_ref<const std::string&>());
        if (!lineup.vehicles.emplace(id, profile(v)).second) throw std::invalid_argument{"Duplicate lineup entity"};
    }
    return json.dump(2) + '\n';
} catch (const Json::exception&) {
    throw std::invalid_argument{"Invalid lineup field type"};
} catch (const std::runtime_error& error) {
    throw std::invalid_argument{error.what()};
}

} // namespace

bool Weapon::contact(TeamDeathmatch& match, SeatId source, SeatId target) const noexcept
{
    if (source == target || !match.active(source) || !match.active(target)) return false;
    if (match.players().at(source).team != match.players().at(target).team) {
        return match.damage(source, target, power);
    }
    // All support vehicles refresh the same shield instead of multiplying it.
    return kind == WeaponKind::guard &&
           match.applyEffect(target, {guardSource, EffectOp::multiply, 50, 200,
                                      std::chrono::seconds{3}, Stacking::refresh, Removal::onDeath});
}

std::string normalizeLineup(std::string_view utf8)
{
    Lineup lineup;
    return parse(utf8, lineup);
}

std::string defaultLineup()
{
    return normalizeLineup(R"({
        "version":1, "vehicles":[
          {"entity":"9d7417d0-9ce3-4793-83be-000000000001","name":"Бастион","drive":"tracked","speed":11,
           "weapon":{"kind":"pulse","power":40,"cooldown":24,"reach":26},
           "equipment":{"operation":"multiply","value":80,"priority":10,"duration":0,"stacking":"refresh","removal":"manual"},
           "skin":{"paint":"#59C3AB","trail":"dust"}},
          {"entity":"9d7417d0-9ce3-4793-83be-000000000002","name":"Аврора","drive":"wheeled","speed":19,
           "weapon":{"kind":"guard","power":30,"cooldown":15,"reach":22},
           "equipment":{"operation":"add","value":-5,"priority":5,"duration":600,"stacking":"refresh","removal":"onDeath"},
           "skin":{"paint":"#F28C38","trail":"spark"}}
        ]})");
}

const VehicleProfile& Lineup::driver(const serialization::MapPackage& map, std::uint32_t seat) const
{
    if (seat && seat <= map.entityIds.size()) {
        const auto it = vehicles.find(map.entityIds[seat - 1]);
        if (it != vehicles.end()) return it->second;
    }
    throw std::invalid_argument{"Seat is not assigned in this lineup"};
}

Lineup loadLineup(const std::filesystem::path& path, const serialization::MapPackage& map)
{
    const auto bytes = core::readBoundedFile(path, 1, maxLineupBytes);
    if (!bytes) throw std::invalid_argument{"Cannot read bounded lineup file"};
    Lineup lineup;
    auto canonical = parse({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, lineup);
    for (const auto& [id, vehicle] : lineup.vehicles) {
        const auto body = std::ranges::find(map.bodies, id, &serialization::MapBody::entityId);
        if (body == map.bodies.end() || body->motion != world::MotionType::dynamic) {
            throw std::invalid_argument{"Lineup requires dynamic scene entities"};
        }
    }
    canonical.append(reinterpret_cast<const char*>(map.revision.data()), map.revision.size());
    lineup.sessionRevision = serialization::mapContentHash(std::as_bytes(std::span{canonical}));
    return lineup;
}

} // namespace kinetik::game
