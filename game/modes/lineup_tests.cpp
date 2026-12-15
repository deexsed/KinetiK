#include <kinetik/game/lineup.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kinetik;

void require(bool ok)
{
    if (!ok) throw std::runtime_error{"Lineup invariant failed"};
}

void reject(auto action)
{
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error{"Invalid lineup accepted"};
}

std::string change(std::string doc, std::string_view from, std::string_view to)
{
    return doc.replace(doc.find(from), from.size(), to);
}

void check(const std::filesystem::path& root)
{
    using namespace game;
    const auto text = defaultLineup();
    require(normalizeLineup(text) == text);
    for (const auto* speed : {"-1", "3", "25", "18446744073709551615", "12.1", "true", "null"}) {
        reject([&] { (void)normalizeLineup(change(text, "\"speed\": 11", std::string{"\"speed\": "} + speed)); });
    }
    const auto invalid = [&](std::string_view from, std::string_view to) {
        reject([&] { (void)normalizeLineup(change(text, from, to)); });
    };
    invalid("\"version\"", "\"version\": 1, \"version\"");
    invalid("\"paint\"", "\"extra\": 1, \"paint\"");
    invalid("000000000002", "000000000001");
    invalid("Бастион", "a\\u0000b");
    invalid("Бастион", "\xff");
    invalid("pulse", "unknown");
    invalid("#59C3AB", "#12gg34");
    invalid("dust", "bad");
    invalid("\"operation\"", "\"stacking\": \"stack\", \"operation\"");
    invalid("\"cooldown\": 24", "\"cooldown\": 0");
    invalid("\"value\": 80", "\"value\": 201");
    invalid("\"value\": 80", "\"value\": -1");
    reject([] { (void)normalizeLineup(std::string(maxLineupBytes + 1, ' ')); });
    reject([] { (void)normalizeLineup(std::string(100, '[')); });

    serialization::MapPackage map{};
    for (const auto* uuid : {"9d7417d0-9ce3-4793-83be-000000000001", "9d7417d0-9ce3-4793-83be-000000000002"}) {
        map.entityIds.push_back(core::parseUuid(uuid));
        map.bodies.push_back({map.entityIds.back(), world::MotionType::dynamic, 1000, false, 0});
    }
    std::filesystem::create_directories(root);
    const auto file = root / u8"Боевой состав.json";
    const auto load = [&](const std::string& contents) {
        std::ofstream out{file, std::ios::binary};
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << contents;
        out.close();
        return loadLineup(file, map);
    };
    const auto original = load(text);
    require(load(" \n" + text).sessionRevision == original.sessionRevision);
    auto variant = load(change(text, "\"speed\": 11", "\"speed\": 16"));
    reject([&] { (void)original.driver(map, 0); });
    reject([&] { (void)original.driver(map, 3); });
    const auto& defender = original.driver(map, 1);
    const auto& scout = variant.vehicles.at(map.entityIds[0]);
    const auto& support = original.vehicles.at(map.entityIds[1]);
    require(defender.role() == "Defender" && scout.role() == "Scout" && support.role() == "Support");
    constexpr std::array<SeatId, 3> seats{1, 2, 3};
    TeamDeathmatch match{MatchConfig::parse("30,3,1"), seats};
    require(match.applyEffect(1, defender.equipment));
    require(!support.weapon.contact(match, 3, 1));
    match.start();
    require(!defender.weapon.contact(match, 1, 3) && !support.weapon.contact(match, 3, 3));
    require(support.weapon.contact(match, 3, 1) && support.weapon.contact(match, 3, 1));
    require(match.hasEffect(1, guardSource) && match.players().at(3).damageDealt == 0);
    require(support.weapon.contact(match, 2, 1) && match.players().at(1).health == 88);
    for (int i = 0; i < 180; ++i) match.advance([](SeatId) { return true; });
    require(!match.hasEffect(1, guardSource) && support.weapon.contact(match, 2, 1));
    require(match.players().at(1).health == 64 && match.players().at(2).damageDealt == 36);
    require(variant.sessionRevision != original.sessionRevision && scout.tuning.maxSpeed == 16);
    const auto painted = load(change(text, "#59C3AB", "#ff0000"));
    const auto& red = painted.vehicles.at(map.entityIds[0]);
    require(red.skin.paint == std::array{1.f, 0.f, 0.f} && red.tuning == defender.tuning &&
            red.equipment == defender.equipment && red.weapon.power == defender.weapon.power);
    map.revision[0] = std::byte{42};
    require(load(text).sessionRevision != original.sessionRevision);
    map.bodies.front().motion = world::MotionType::staticBody;
    reject([&] { (void)load(text); });
    map.bodies.clear();
    reject([&] { (void)load(text); });
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2);
    check(argv[1]);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
