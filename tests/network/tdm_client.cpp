#include "impairment.hpp"
#include <kinetik/core/time.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <array>
#include <bitset>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {

using namespace kinetik;
using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = core::MonotonicClock;
constexpr auto second = std::chrono::duration_cast<core::SimulationTicks>(1s).count();
constexpr std::size_t fullPairs = 8;
constexpr std::size_t fullSeats = fullPairs * 2;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void report(Client& client, NetworkId seat, const Snapshot& frame, bool draw, bool damaged, bool killed,
            bool respawned, unsigned postMatchInputs)
{
    const auto match = *frame.match;
    const auto generation = frame.generation;
    std::cout << "network " << client.diagnostics() << std::endl;
    require(client.leave(), "Timed out waiting for the server to confirm departure");
    std::cout << "seat=" << seat << " score=" << match.scores[0] << ':' << match.scores[1] << " draw=" << draw
              << " remaining_ticks=" << match.remainingTicks << " generation=" << generation
              << " damaged=" << damaged << " killed=" << killed << " respawned=" << respawned
              << " post_match_inputs=" << postMatchInputs << " result=passed\n";
}

void runFull(const serialization::MapPackage& map, Client& client, NetworkId seat)
{
    constexpr auto initialTicks = 15 * second;
    constexpr auto respawnTicks = 10 * second;
    constexpr std::array<std::uint16_t, 2> expected{fullPairs, 0};
    constexpr auto floorIndex = fullSeats + fullPairs;
    require(map.entityIds.size() == floorIndex + 1, "Missing vehicles, gates or floor in full TDM arena");
    const bool late = seat == 0;
    const bool attacks = seat % 2 != 0;
    // Five admission batches can each take up to ten seconds. Match time
    // starts only after every seat has entered the session.
    auto deadline = Clock::now() + (late ? 10s : 60s);
    auto nextInteract = Clock::now();
    auto remaining = initialTicks;
    std::uint64_t sequence{};
    std::uint32_t ack{};
    std::optional<std::uint32_t> firstPlayingAck;
    std::optional<std::uint64_t> finishedTick;
    std::bitset<fullPairs> damaged;
    bool waiting{}, segmentConfirmed{}, hitConfirmed{};
    while (Clock::now() < deadline) {
        const auto now = Clock::now();
        const bool interact = attacks && firstPlayingAck.has_value() && !finishedTick && now >= nextInteract;
        if (interact) nextInteract = now + 350ms;
        client.update({.interact = interact});
        std::this_thread::sleep_for(2ms);
        const auto& frame = client.latest();
        if (!client.ready() || frame.sequence == sequence || frame.generation != client.generation()) {
            continue;
        }
        sequence = frame.sequence;
        require(frame.match && frame.match->scoreLimit == fullPairs && frame.actors.size() == fullSeats,
                "Full TDM snapshot lost its fixed roster or configuration");
        const auto& match = *frame.match;
        const bool playing = match.phase == MatchPhase::playing;
        const bool finished = match.phase == MatchPhase::finished;
        require(frame.processed >= ack && (!late || (finished && frame.processed == 0)),
                "Full TDM acknowledgement regressed or leaked to the late observer");
        ack = frame.processed;
        require(match.remainingTicks > 0 && match.remainingTicks <= remaining &&
                    (!finishedTick || (finished && match.remainingTicks == remaining)),
                "Full TDM clock expired, increased or changed after the score limit");
        remaining = match.remainingTicks;

        std::bitset<fullPairs> open;
        unsigned kills{};
        for (std::size_t index = 0; index < fullSeats; ++index) {
            const auto& actor = frame.actors[index];
            const bool attacker = index % 2 == 0;
            require(actor.id == index + 1 && actor.participant && actor.vehicle &&
                        actor.vehicle->kind == (attacker ? physics::VehicleKind::tracked : physics::VehicleKind::wheeled),
                    "Full TDM snapshot lost a seat or changed its vehicle kind");
            const auto& player = *actor.participant;
            require(player.team == index % 2 && player.life == 0,
                    "Full TDM snapshot changed a team or respawned a vehicle");
            if (attacker) {
                require(player.health == 100 && player.respawnTicks == 0, "Full TDM attacker took damage");
                continue;
            }
            const auto pair = index / 2;
            open[pair] = client.destroyed(map.entityIds[fullSeats + pair]);
            require(player.health == 100 || (open[pair] && (player.health == 50 || player.health == 0)),
                    "Full TDM target took damage through a closed gate or in an unexpected amount");
            require(player.health == 0 ? player.respawnTicks > 0 && player.respawnTicks <= respawnTicks :
                        player.respawnTicks == 0, "Unexpected full TDM respawn countdown");
            if (player.health == 50) damaged.set(pair);
            if (player.health == 0) {
                require(late || damaged[pair], "Full TDM target fell without a preceding 50 HP snapshot");
                ++kills;
            }
        }
        require(!client.destroyed(map.entityIds[floorIndex]) && frame.generation <= open.count() &&
                    (frame.generation != 0 || open.none()), "Full TDM destruction generation disagrees with the gates");
        require(match.scores[0] == kills && match.scores[1] == 0, "Full TDM score disagrees with the number of kills");

        if (!attacks || !playing) {
            require(match.feedback == ContactFeedback::none, "Unexpected private full TDM contact feedback");
        } else {
            const auto& target = *frame.actors[seat].participant;
            if (match.feedback == ContactFeedback::segment) {
                require(open[seat / 2] && target.health == 100, "False full TDM segment confirmation");
                segmentConfirmed = true;
            }
            if (match.feedback == ContactFeedback::hit) {
                require(target.health < 100, "Full TDM hit confirmation did not damage its target");
                if (target.health == 50) hitConfirmed = true;
            }
            if (match.feedback == ContactFeedback::miss) {
                require(target.health == 0, "Full TDM attack missed before its target fell");
            }
        }

        if (match.phase == MatchPhase::waiting) {
            require(!firstPlayingAck && !finishedTick && remaining == initialTicks && open.none() && kills == 0,
                    "Full TDM advanced before all drivers were ready");
            if (!waiting) {
                waiting = true;
                std::cout << "seat=" << seat << " waiting=1" << std::endl;
            }
            continue;
        }
        if (playing) {
            require(!finishedTick && kills < fullPairs, "Full TDM kept playing after reaching its score limit");
            if (!firstPlayingAck) {
                firstPlayingAck = ack;
                deadline = now + 20s;
            }
            continue;
        }
        require(finished && match.scores == expected && open.all() && frame.generation >= 1 &&
                    (late || (damaged.all() && firstPlayingAck && ack > *firstPlayingAck && remaining < initialTicks)),
                "Full TDM final state is missing combat, destruction, time or command acknowledgements");
        require(!attacks || (segmentConfirmed && hitConfirmed), "Full TDM attacker missed segment or damage feedback");
        if (!finishedTick) finishedTick = frame.tick;
        if (frame.tick - *finishedTick >= second) {
            report(client, seat, frame, false, damaged.all(), true, false, 0);
            return;
        }
    }
    throw std::runtime_error{"Timed out waiting for the full TDM result: " + client.diagnostics()};
}

void run(const std::filesystem::path& package, const char* endpoint, NetworkId seat, std::string_view scenario, bool impaired)
{
    const auto map = serialization::readMapPackage(package / "manifest.kmap");
    Client client{map, endpoint, seat};
    if (impaired) test::enableImpairment();
    if (scenario == "full") {
        runFull(map, client, seat);
        return;
    }
    const bool draw = scenario == "draw";
    const bool arena = scenario != "hud";
    const bool late = seat == 0;
    require(!arena || map.entityIds.size() >= 4, "Missing arena gates");
    const auto deadline = Clock::now() + 20s;
    unsigned postMatchInputs{};
    std::uint64_t sequence{};
    std::optional<std::uint64_t> finishedTick;
    bool waiting{}, playing{}, damaged{}, killed{}, respawned{};
    bool gateOpened{}, segmentConfirmed{}, hitConfirmed{}, missConfirmed{};
    auto nextInteract = Clock::now();
    const auto initialTicks = second * (draw ? 2 : 15);
    const auto expected = draw ? std::array<std::uint16_t, 2>{0, 0} : std::array<std::uint16_t, 2>{2, 0};
    while (Clock::now() < deadline) {
        const auto now = Clock::now();
        const bool interact = !draw && seat == 1 && playing && now >= nextInteract;
        if (interact) {
            nextInteract = now + 350ms;
            postMatchInputs += finishedTick.has_value();
        }
        client.update({.interact = interact});
        std::this_thread::sleep_for(2ms);
        const auto& frame = client.latest();
        if (!client.ready() || frame.sequence == sequence) {
            continue;
        }
        sequence = frame.sequence;
        require(frame.match.has_value() && frame.match->scoreLimit == 2, "Missing expected TDM configuration");
        require(frame.actors.size() == 2 && frame.actors[0].id == 1 && frame.actors[1].id == 2 &&
                    frame.actors[0].participant && frame.actors[1].participant,
                "TDM snapshot lost a vehicle participant");
        const auto& attacker = *frame.actors[0].participant;
        const auto& target = *frame.actors[1].participant;
        const auto& match = *frame.match;
        require(attacker.team == 0 && target.team == 1 && attacker.health == 100 && attacker.respawnTicks == 0 &&
                    attacker.life == 0,
                "Unexpected team assignment or health loss of the idle or attacking vehicle");

        if (seat != 1 || draw || match.phase != MatchPhase::playing) {
            require(match.feedback == ContactFeedback::none, "Unexpected private contact feedback");
        } else {
            if (match.feedback == ContactFeedback::segment) {
                require(arena && frame.generation == 1 && target.health == 100, "False segment confirmation");
                segmentConfirmed = true;
            }
            if (match.feedback == ContactFeedback::hit && target.health == 50) hitConfirmed = true;
            if (match.feedback == ContactFeedback::miss && target.health == 0) missConfirmed = true;
        }
        if (arena) {
            const bool open = client.destroyed(map.entityIds[2]);
            require(!client.destroyed(map.entityIds[3]) && client.generation() == (open ? 1u : 0u) &&
                        frame.generation <= client.generation(), "Destruction state disagrees with the gates");
            if (draw || match.phase == MatchPhase::waiting) {
                require(!open, "Gate was destroyed without a playing driver");
            }
            if (frame.generation == 0) {
                require(target.health == 100 && match.scores[0] == 0, "Contact bypassed the closed gate");
            } else if (!gateOpened) {
                if (!late) {
                    require(match.phase == MatchPhase::playing && target.health == 100 && match.scores[0] == 0,
                            "Opening the gate changed health or awarded a point");
                }
                gateOpened = true;
            }
        }
        if (late) {
            require(match.phase == MatchPhase::finished && frame.processed == 0,
                    "Late observer missed the final state or inherited driver commands");
        }
        if (draw) {
            require(target.health == 100 && target.respawnTicks == 0 && target.life == 0 && match.scores == expected,
                    "A passive match dealt damage or changed the score");
        }
        if (match.phase == MatchPhase::waiting) {
            require(!playing && !finishedTick && match.remainingTicks == initialTicks && match.scores[0] == 0 &&
                        match.scores[1] == 0 && target.health == 100 && target.life == 0,
                    "TDM clock or combat advanced before both players were ready");
            if (!waiting) {
                waiting = true;
                std::cout << "seat=" << seat << " waiting=1" << std::endl;
            }
            continue;
        }
        if (match.phase == MatchPhase::playing) {
            require(!finishedTick && match.remainingTicks > 0 && match.remainingTicks <= initialTicks,
                    "TDM timer left its allowed range or the finished match resumed");
            playing = true;
            if (!draw) {
                require(match.scores[0] <= 1 && match.scores[1] == 0, "Unexpected score in running TDM match");
                const auto expectedLife = match.scores[0] == 1 && target.health != 0 ? 1u : 0u;
                require(target.life == expectedLife && (!respawned || target.life == 1),
                        "The replicated life counter changed outside a successful respawn");
                if (target.health == 50 && match.scores[0] == 0) {
                    require(target.respawnTicks == 0, "A live target started its respawn timer");
                    damaged = true;
                }
                if (target.health == 0) {
                    require(damaged && match.scores[0] == 1 && target.respawnTicks > 0 && target.respawnTicks <= second,
                            "First kill did not award exactly one point and start the configured respawn");
                    killed = true;
                }
                if (killed && target.health == 100) {
                    require(target.respawnTicks == 0 && match.scores[0] == 1,
                            "Respawn did not restore full health and preserve the score");
                    respawned = true;
                }
            }
            continue;
        }

        require(match.phase == MatchPhase::finished && (playing || late) && match.scores == expected,
                "TDM ended in an unexpected state or the final score changed");
        if (draw) {
            require(match.remainingTicks == 0, "The scoreless match ended before its time limit");
        } else {
            require((late || (damaged && killed && respawned)) && match.remainingTicks > 0 && (!arena || gateOpened),
                    "The score limit did not finish combat after damage, a kill and a respawn");
            if (seat == 1) {
                require(!arena || segmentConfirmed, "Driver missed segment contact confirmation");
                require(hitConfirmed, "Driver missed damage confirmation");
                require(missConfirmed, "No miss reported when contacting an inactive vehicle");
            }
            require(target.health == 0 && target.life == 1, "The final kill changed the replicated respawn count");
        }
        if (!finishedTick) {
            finishedTick = frame.tick;
        }
        if (frame.tick - *finishedTick >= second && (seat != 1 || draw || postMatchInputs >= 2)) {
            report(client, seat, frame, draw, damaged, killed, respawned, postMatchInputs);
            return;
        }
    }
    throw std::runtime_error{"Timed out waiting for the final TDM result: " + client.diagnostics()};
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    const bool impaired = argc == 6 && asciiArgument(argv[5]) == "impaired";
    require(argc == 5 || impaired, "Usage: kinetik-tdm-client <package> <endpoint> <seat> <combat|draw|hud|full> [impaired]");
    const auto endpoint = asciiArgument(argv[2]);
    const auto role = asciiArgument(argv[3]);
    const auto scenario = asciiArgument(argv[4]);
    NetworkId seat{};
    const auto end = role.data() + role.size();
    const auto [pos, error] = std::from_chars(role.data(), end, seat);
    require(error == std::errc{} && pos == end &&
                ((seat <= fullSeats && scenario == "full") ||
                 (role.size() == 1 && ((seat <= 2 && (scenario == "combat" || scenario == "draw")) ||
                                       (seat == 1 && scenario == "hud")))),
            "Unknown TDM seat or scenario");
    run(std::filesystem::path{argv[1]}, endpoint.c_str(), seat, scenario, impaired);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
