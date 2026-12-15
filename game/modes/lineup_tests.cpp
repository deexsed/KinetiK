#include <kinetik/game/admission.hpp>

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

void writeFixture(const std::filesystem::path& path, const std::string& contents)
{
    std::ofstream out{path, std::ios::binary};
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << contents;
    out.close();
}

void checkAdmission(const std::filesystem::path& root, const serialization::MapPackage& map,
                    const game::Lineup& lineup, const game::Lineup& changed)
{
    using namespace game;
    const auto path = root / u8"Допуск матча.json";
    const auto ticket = root / u8"Билет игрока";
    const std::string first(64, 'a'), second(64, 'b');
    const std::string manifest = R"({"matchId":"ac83451f-6a7c-45e2-8932-0a19037cef0e","players":[
        {"seat":1,"entity":"9d7417d0-9ce3-4793-83be-000000000001","secret":")" + first + R"("},
        {"seat":2,"entity":"9d7417d0-9ce3-4793-83be-000000000002","secret":")" + second + R"("}]})";
    writeFixture(path, manifest);
    const auto admission = loadAdmission(path, map, lineup);
    require(core::uuidString(admission.matchId) == "ac83451f-6a7c-45e2-8932-0a19037cef0e");
    writeFixture(ticket, first);
    const auto proof = ticketProof(ticket, lineup);
    require(admission.accepts(1, proof) && !admission.accepts(2, proof) && !admission.accepts(0, proof));
    require(!admission.accepts(1, lineup.sessionRevision) && !admission.accepts(1, ticketProof(ticket, changed)));
    writeFixture(ticket, second + '\n');
    require(admission.accepts(2, ticketProof(ticket, lineup)));
    for (const auto& bad : {first + "\r\n", first + "x", first.substr(1), std::string(64, '0'),
                            std::string(64, 'A'), std::string(64, 'g'), std::string(64, '\0')}) {
        writeFixture(ticket, bad);
        reject([&] { (void)ticketProof(ticket, lineup); });
    }
    const auto invalid = [&](std::string_view from, std::string_view to) {
        writeFixture(path, change(manifest, from, to));
        reject([&] { (void)loadAdmission(path, map, lineup); });
    };
    invalid(second, first);
    invalid("000000000001", "000000000002");
    invalid("\"seat\":1", "\"seat\":1,\"seat\":1");
    invalid("\"seat\":1", "\"seat\":1,\"extra\":1");
    invalid("\"seat\":2", "\"seat\":0");
    invalid("\"seat\":2", "\"seat\":4294967298");
    invalid("\"seat\":2", "\"seat\":2.0");
    invalid("ac83451f", "AC83451F");
    invalid("ac83451f-6a7c-45e2-8932-0a19037cef0e", "00000000-0000-0000-0000-000000000000");
    invalid(manifest, manifest.substr(0, manifest.find("},")) + "}]}");
    invalid(manifest, manifest + std::string(8192, ' '));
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
    invalid("Бастион", "   ");
    invalid("Бастион", "A\\u2028B");
    invalid("000000000001", "00000000000A");
    invalid("tracked", "invalid");
    invalid("weapon", "unknown");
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
        writeFixture(file, contents);
        return loadLineup(file, map);
    };
    const auto original = load(text);
    require(load(" \n" + text).sessionRevision == original.sessionRevision);
    auto variant = load(change(text, "\"speed\": 11", "\"speed\": 16"));
    checkAdmission(root, map, original, variant);
    reject([&] { (void)original.driver(map, 0); });
    reject([&] { (void)original.driver(map, 3); });
    const auto& defender = original.driver(map, 1);
    const auto& scout = variant.vehicles.at(map.entityIds[0]);
    const auto& support = original.vehicles.at(map.entityIds[1]);
    require(defender.role() == "Defender" && scout.role() == "Scout" && support.role() == "Support");
    require(defender.tuning.kind == physics::VehicleKind::tracked && defender.skin.trail == Trail::dust &&
            defender.equipment.operation == EffectOp::multiply && defender.equipment.removal == Removal::manual);
    require(support.tuning.kind == physics::VehicleKind::wheeled && support.skin.trail == Trail::spark &&
            support.equipment.operation == EffectOp::add && support.equipment.removal == Removal::onDeath);
    const auto plain = load(change(change(text, "multiply", "override"), "dust", "none"));
    require(plain.driver(map, 1).equipment.operation == EffectOp::overrideValue &&
            plain.driver(map, 1).skin.trail == Trail::none);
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
