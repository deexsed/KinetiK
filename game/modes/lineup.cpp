#include <kinetik/game/lineup.hpp>

#include <kinetik/core/file.hpp>
#include <lineup/validate.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>

namespace kinetik::game {
namespace {

VehicleProfile profile(contracts::LineupProfile&& data)
{
    using Op = contracts::LineupProfile::Operation;
    using Track = contracts::LineupProfile::Trail;
    using enum physics::VehicleKind;
    auto tuning = physics::vehicleTuning(data.wheeled ? wheeled : tracked);
    tuning.maxSpeed = static_cast<float>(data.speed);
    const Weapon weapon{data.guard ? WeaponKind::guard : WeaponKind::pulse, data.power,
                        core::SimulationTicks{data.cooldown}, static_cast<float>(data.reach)};
    const auto op = data.operation == Op::add ? EffectOp::add :
                    data.operation == Op::multiply ? EffectOp::multiply : EffectOp::overrideValue;
    const Effect gear{equipmentSource, op, data.value, data.priority, core::SimulationTicks{data.duration},
                      Stacking::refresh, data.removeOnDeath ? Removal::onDeath : Removal::manual};
    gear.validate();
    Skin skin;
    skin.trail = data.trail == Track::spark ? Trail::spark : data.trail == Track::dust ? Trail::dust : Trail::none;
    std::ranges::transform(data.paint, skin.paint.begin(), [](unsigned value) {
        const float s = static_cast<float>(value) / 255.f;
        return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
    });
    return {std::move(data.name), tuning, weapon, gear, skin};
}

std::string parse(std::string_view text, Lineup& lineup) try
{
    if (text.empty() || text.size() > maxLineupBytes) throw std::invalid_argument{"Invalid lineup size"};
    const auto json = serialization::detail::parseDocument(std::as_bytes(std::span{text}), "lineup");
    for (auto& [id, data] : contracts::validateLineup(json)) {
        lineup.vehicles.emplace(id, profile(std::move(data)));
    }
    return json.dump(2) + '\n';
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
           "equipment":{"operation":"multiply","value":80,"priority":10,"duration":0,"removal":"manual"},
           "skin":{"paint":"#59C3AB","trail":"dust"}},
          {"entity":"9d7417d0-9ce3-4793-83be-000000000002","name":"Аврора","drive":"wheeled","speed":19,
           "weapon":{"kind":"guard","power":30,"cooldown":15,"reach":22},
           "equipment":{"operation":"add","value":-5,"priority":5,"duration":600,"removal":"onDeath"},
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
    return parseLineup({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, map);
}

Lineup parseLineup(std::string_view utf8, const serialization::MapPackage& map)
{
    Lineup lineup;
    auto canonical = parse(utf8, lineup);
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
