#include <kinetik/core/time.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <array>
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

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void run(const std::filesystem::path& package, const char* endpoint, NetworkId seat, std::string_view scenario)
{
    const auto map = serialization::readMapPackage(package / "manifest.kmap");
    const bool draw = scenario == "draw";
    const bool arena = scenario != "hud";
    const bool late = seat == 0;
    require(!arena || map.entityIds.size() >= 4, "Missing arena gates");
    Client client{map, endpoint, seat};
    const auto deadline = Clock::now() + 20s;
    unsigned postMatchInputs{};
    std::uint64_t sequence{};
    std::optional<std::uint64_t> finishedTick;
    bool waiting{}, playing{}, damaged{}, killed{}, respawned{};
    bool gateOpened{}, segmentConfirmed{}, hitConfirmed{}, missConfirmed{};
    auto nextInteract = Clock::now();
    constexpr auto second = std::chrono::duration_cast<core::SimulationTicks>(1s).count();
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
            const auto scores = match.scores;
            const auto remaining = match.remainingTicks;
            const auto generation = frame.generation;
            require(client.leave(), "Server did not release the TDM peer");
            std::cout << "seat=" << seat << " score=" << scores[0] << ':' << scores[1] << " draw=" << draw
                      << " remaining_ticks=" << remaining << " generation=" << generation
                      << " damaged=" << damaged << " killed=" << killed << " respawned=" << respawned
                      << " post_match_inputs=" << postMatchInputs << " result=passed\n";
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
    require(argc == 5, "Usage: kinetik-tdm-client <package> <endpoint> <0|1|2> <combat|draw|hud>");
    const auto endpoint = asciiArgument(argv[2]);
    const auto role = asciiArgument(argv[3]);
    const auto scenario = asciiArgument(argv[4]);
    require(((role == "0" || role == "1" || role == "2") && (scenario == "combat" || scenario == "draw")) ||
                (role == "1" && scenario == "hud"),
            "Unknown TDM seat or scenario");
    run(std::filesystem::path{argv[1]}, endpoint.c_str(), static_cast<NetworkId>(role.front() - '0'), scenario);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
