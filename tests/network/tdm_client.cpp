#include "impairment.hpp"
#include <kinetik/core/time.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <bitset>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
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
    require(client.leave(), "Server did not confirm departure");
    std::cout << "seat=" << seat << " score=" << match.scores[0] << ':' << match.scores[1] << " draw=" << draw
              << " remaining_ticks=" << match.remainingTicks << " generation=" << generation
              << " damaged=" << damaged << " killed=" << killed << " respawned=" << respawned
              << " post_match_inputs=" << postMatchInputs << " result=passed\n";
}

template<std::size_t seats>
void runBots(const serialization::MapPackage& map, Client& client, bool late)
{
    static_assert(seats == 2 || seats == 4);
    constexpr bool teams = seats == 4;
    constexpr auto limit = teams ? 5 : 3;
    constexpr auto duration = 30 * second;
    require(map.entityIds.size() >= 5, "Missing vehicles, gates or floor in bot arena");
    bool solid = false;
    if constexpr (!teams) {
        const auto central = std::ranges::find(map.bodies, map.entityIds[2], &serialization::MapBody::entityId);
        require(central != map.bodies.end() && central->motion == world::MotionType::staticBody,
                "Missing static obstacle in bot arena");
        solid = !central->segment;
    }
    const auto label = teams ? "teams" : "bots";
    float lateralTravel{};
    const auto deadline = Clock::now() + (late ? 10s : 40s);
    std::uint64_t sequence{};
    std::optional<std::uint64_t> finishedTick;
    std::optional<Match> finalMatch;
    std::array<Participant, seats> finalPlayers{};
    std::array<std::array<float, 3>, seats> spawns{};
    std::bitset<seats> moved;
    bool waiting{}, playing{}, damaged{}, killed{}, respawned{};
    auto remaining = duration;
    std::array<std::uint16_t, 2> scores{};
    while (Clock::now() < deadline) {
        client.update({});
        std::this_thread::sleep_for(2ms);
        const auto& frame = client.latest();
        if (!client.ready() || frame.sequence == sequence || frame.generation != client.generation()) continue;
        sequence = frame.sequence;
        require(frame.match && frame.match->scoreLimit == limit && frame.actors.size() == seats &&
                    frame.processed == 0 && frame.match->feedback == ContactFeedback::none,
                "Bot observer lost its roster, configuration or read-only role");
        const auto& match = *frame.match;
        require(match.remainingTicks <= remaining && match.scores[0] >= scores[0] && match.scores[1] >= scores[1] &&
                    (!late || match.phase == MatchPhase::finished),
                "Bot match clock or score regressed, or late observer missed the final state");
        remaining = match.remainingTicks;
        scores = match.scores;

        const bool gate = !teams && client.destroyed(map.entityIds[2]);
        require((!solid || !gate) && frame.generation == (gate ? 1u : 0u) && !client.destroyed(map.entityIds[3]) &&
                    !client.destroyed(map.entityIds[4]),
                "Bot arena destruction state does not match the central gate");
        std::array<Participant, seats> players{};
        std::array<unsigned, 2> teamDeaths{};
        for (std::size_t i = 0; i < seats; ++i) {
            const auto& actor = frame.actors[i];
            const auto team = i % 2;
            const auto kind = team == 0 ? physics::VehicleKind::tracked : physics::VehicleKind::wheeled;
            require(actor.id == i + 1 && actor.vehicle && actor.vehicle->kind == kind && actor.participant &&
                        actor.participant->team == team,
                    "Bot snapshot lost a participant, vehicle kind or team");
            const auto& bot = *actor.participant;
            players[i] = bot;
            const auto down = bot.health == 0;
            teamDeaths[team] += bot.life + down;
            require((bot.health == 100 || ((teams || solid || gate) && (bot.health == 50 || down))) &&
                        (down ? bot.respawnTicks > 0 && bot.respawnTicks <= second : bot.respawnTicks == 0),
                    "Bot health, score and respawn state disagree");
            if (match.phase == MatchPhase::waiting) spawns[i] = actor.position;
            if (match.phase == MatchPhase::playing) {
                require(waiting, "Bot observer missed the starting positions");
                const float dx = actor.position[0] - spawns[i][0];
                const float dz = actor.position[2] - spawns[i][2];
                lateralTravel = std::max(lateralTravel, std::abs(dx));
                if (std::hypot(dx, dz) > 0.25f &&
                    std::hypot(actor.velocity[0], actor.velocity[2]) > 0.5f) {
                    moved.set(i);
                }
                damaged |= bot.health == 50;
                killed |= down;
                respawned |= bot.life > 0;
            }
        }
        require(teamDeaths[0] == scores[1] && teamDeaths[1] == scores[0],
                "Bot team deaths do not match the opposing score");
        if (match.phase == MatchPhase::waiting) {
            require(!playing && !finishedTick && remaining == duration && !gate && scores[0] == 0 && scores[1] == 0,
                    "Bot match advanced before all drivers were ready or returned to waiting");
            if (!waiting) {
                waiting = true;
                std::cout << label << "=waiting" << std::endl;
            }
            continue;
        }
        if (match.phase == MatchPhase::playing) {
            require(!finishedTick && remaining > 0 && scores[0] < limit && scores[1] < limit,
                    "Bot match kept playing after reaching its end condition");
            if (!playing) {
                playing = true;
                std::cout << label << "=playing" << std::endl;
            }
            continue;
        }
        require(match.phase == MatchPhase::finished && remaining > 0 && std::max(scores[0], scores[1]) == limit &&
                    std::min(scores[0], scores[1]) < limit && (teams || solid || gate),
                "Bot match did not reach its score limit before timeout");
        if (!late) {
            require(waiting && playing, "Bot observer missed a match phase");
            require(!solid || lateralTravel > 2.f, "Neither bot travelled past the edge of the four-metre wall");
            for (std::size_t i = 0; i < seats; ++i) {
                if (!moved[i]) throw std::runtime_error{"Bot did not leave spawn " + std::to_string(i + 1)};
            }
            require(damaged, "Bot observer missed the first health loss");
            require(killed, "Bot observer missed an elimination");
            require(respawned, "Bot observer missed a respawn");
        }
        if (!finishedTick) {
            finishedTick = frame.tick;
            finalMatch = match;
            finalPlayers = players;
        } else {
            require(match == *finalMatch && players == finalPlayers, "Finished bot match state changed");
        }
        if (frame.tick - *finishedTick >= second) {
            if (!late) std::cout << "max_lateral_m=" << lateralTravel << '\n';
            std::cout << "bots_moved=" << moved.count() << '\n';
            for (std::size_t i = 0; i < players.size(); ++i) {
                const auto& bot = players[i];
                std::cout << "bot=" << i + 1 << " health=" << static_cast<unsigned>(bot.health)
                          << " life=" << bot.life << " respawn_ticks=" << bot.respawnTicks << '\n';
            }
            report(client, 0, frame, false, damaged, killed, respawned, 0);
            return;
        }
    }
    throw std::runtime_error{"Timed out waiting for the bot TDM result: " + client.diagnostics()};
}

void runFull(const serialization::MapPackage& map, Client& client, NetworkId seat, bool late)
{
    constexpr auto initialTicks = 15 * second;
    constexpr auto respawnTicks = 10 * second;
    constexpr std::array<std::uint16_t, 2> expected{fullPairs, 0};
    constexpr auto floorIndex = fullSeats + fullPairs;
    require(map.entityIds.size() == floorIndex + 1, "Missing vehicles, gates or floor in full TDM arena");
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
        require(frame.processed >= ack && (seat || frame.processed == 0) && (!late || finished),
                "Full TDM acknowledgement regressed, leaked to an observer or preceded the expected final state");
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
                    (late || (damaged.all() && firstPlayingAck && (!seat || ack > *firstPlayingAck) &&
                              remaining < initialTicks)),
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

void run(const std::filesystem::path& package, const char* endpoint, NetworkId seat, std::string_view scenario,
         bool liveObserver, bool impaired)
{
    const auto map = serialization::readMapPackage(package / "manifest.kmap");
    Client client{map, endpoint, seat};
    if (impaired) test::enableImpairment();
    const bool late = seat == 0 && !liveObserver;
    if (scenario == "full") {
        runFull(map, client, seat, late);
        return;
    }
    if (scenario == "bots") {
        runBots<2>(map, client, late);
        return;
    }
    if (scenario == "teams") {
        runBots<4>(map, client, late);
        return;
    }
    const bool shield = scenario == "shield";
    unsigned shieldHealth = 100;
    const bool draw = scenario == "draw";
    const bool moving = scenario == "moving";
    const std::size_t attackerIndex = moving ? 1 : 0;
    const std::size_t targetIndex = 1 - attackerIndex;
    const bool attacks = !draw && seat == attackerIndex + 1;
    const bool arena = scenario != "hud";
    require(!arena || map.entityIds.size() >= 4, "Missing arena gates");
    const auto deadline = Clock::now() + (liveObserver ? 35s : 20s);
    unsigned postMatchInputs{};
    std::uint64_t sequence{};
    std::optional<std::uint64_t> finishedTick;
    bool waiting{}, playing{}, damaged{}, killed{}, respawned{};
    bool gateOpened{}, segmentConfirmed{}, hitConfirmed{}, missConfirmed{};
    std::bitset<2> moved;
    bool driving = false;
    bool turned{}, offAxisMiss{}, centered{};
    float turret{};
    auto nextInteract = Clock::now();
    const auto initialTicks = second * (draw ? 2 : moving ? 7 : 15);
    std::array<std::uint16_t, 2> expected{};
    if (!draw) expected[attackerIndex] = moving ? 1 : 2;
    while (Clock::now() < deadline) {
        const auto now = Clock::now();
        const bool readyToPulse = moved.all() && turned && (!offAxisMiss || centered) && !killed;
        // After the expected miss, wait for the server to confirm the next
        // life. A periodic input can otherwise land on the respawn tick.
        const bool ready = moving ? readyToPulse : !killed || !missConfirmed || respawned;
        const bool interact = attacks && playing && now >= nextInteract && (ready || finishedTick);
        if (interact) {
            nextInteract = now + 350ms;
            postMatchInputs += finishedTick.has_value();
        }
        client.update({.throttle = driving ? 0.45f : 0.f, .brake = moving && seat && !driving ? 1.f : 0.f,
                       .turret = turret, .interact = interact});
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
        const auto& attacker = *frame.actors[attackerIndex].participant;
        const auto& target = *frame.actors[targetIndex].participant;
        const auto& match = *frame.match;
        require(attacker.team == attackerIndex && target.team == targetIndex && attacker.health == 100 &&
                    attacker.respawnTicks == 0 && attacker.life == 0,
                "Unexpected team assignment or health loss of the idle or attacking vehicle");

        if (!attacks || match.phase != MatchPhase::playing) {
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
                require(target.health == 100 && match.scores[attackerIndex] == 0, "Contact bypassed the closed gate");
            } else if (!gateOpened) {
                if (!late) {
                    require(match.phase == MatchPhase::playing && target.health == 100 && match.scores[attackerIndex] == 0,
                            "Opening the gate changed health or awarded a point");
                }
                gateOpened = true;
            }
        }
        if (!seat) require(frame.processed == 0, "Observer inherited driver inputs");
        if (late) {
            require(match.phase == MatchPhase::finished, "Late observer missed the final state");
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
            if (moving) {
                for (std::size_t i = 0; i < moved.size(); ++i) {
                    const auto& actor = frame.actors[i];
                    const auto kind = i == 0 ? physics::VehicleKind::tracked : physics::VehicleKind::wheeled;
                    require(actor.vehicle && actor.vehicle->kind == kind, "Incorrect chassis in moving match");
                    // Both spawn seven metres from the gate, facing each other.
                    const float direction = i == 0 ? -1.f : 1.f;
                    const float distance = 7.f + direction * actor.position[2];
                    if (!moved.test(i) && distance > 0.25f && direction * actor.velocity[2] > 0.5f) {
                        moved.set(i);
                        std::cout << "moving_seat=" << actor.id << " approach_m=" << distance
                                  << " speed_mps=" << direction * actor.velocity[2] << " tick=" << frame.tick << std::endl;
                    }
                    if (i + 1 == seat) driving = !killed && distance < 1.25f;
                }
                require(!gateOpened || moved.all(), "Gate opened before both drivers approached it");
                // Both clients must see the turn away from the gate and the return.
                constexpr float offAxisYaw = 0.7f;
                const float yaw = frame.actors[attackerIndex].vehicle->turretYaw;
                turned |= yaw >= offAxisYaw;
                centered |= turned && std::abs(yaw) < 0.025f;
                require(!gateOpened || centered, "Gate opened before both turret poses replicated");
                if (attacks) {
                    if (!offAxisMiss && match.feedback == ContactFeedback::miss) {
                        require(yaw >= offAxisYaw && !gateOpened && target.health == 100,
                                "Off-axis pulse changed the gate or target");
                        offAxisMiss = true;
                        std::cout << "off_axis_miss_rad=" << yaw << " tick=" << frame.tick << '\n';
                    }
                    require(!centered || offAxisMiss, "Turret returned before the off-axis miss");
                    // Ease back towards the centre using authoritative snapshots.
                    turret = turned ? 0.f : 1.f;
                    if (offAxisMiss && !centered) {
                        turret = std::clamp(-2.f * yaw, -1.f, 1.f);
                    }
                }
            }
            if (!draw) {
                const auto points = match.scores[attackerIndex];
                require(points <= 1 && match.scores[targetIndex] == 0, "Unexpected score in running TDM match");
                const auto expectedLife = points == 1 && target.health != 0 ? 1u : 0u;
                require(target.life == expectedLife && (!respawned || target.life == 1),
                        "The replicated life counter changed outside a successful respawn");
                if (shield && target.life == 1 && shieldHealth != target.health) {
                    require(shieldHealth == target.health + 25u, "Shield did not halve the incoming hit");
                    shieldHealth = target.health;
                }
                if (target.health == 50 && points == 0) {
                    require(target.respawnTicks == 0, "A live target started its respawn timer");
                    damaged = true;
                }
                if (target.health == 0) {
                    require(damaged && points == 1 && target.respawnTicks > 0 && target.respawnTicks <= second,
                            "First kill did not award exactly one point and start the configured respawn");
                    killed = true;
                }
                if (killed && !respawned && target.health == 100) {
                    require(target.respawnTicks == 0 && points == 1,
                            "Respawn did not restore full health and preserve the score");
                    respawned = true;
                    // Give every recipient a full input interval at 100 HP.
                    if (attacks && !moving) nextInteract = now + 350ms;
                }
            }
            continue;
        }

        require(match.phase == MatchPhase::finished && (playing || late) && match.scores == expected,
                "TDM ended in an unexpected state or the final score changed");
        if (draw) {
            require(match.remainingTicks == 0, "The scoreless match ended before its time limit");
        } else {
            require(late || damaged, "Missing 50 HP before the first elimination");
            require(late || killed, "Missing the first elimination");
            require(late || !shield || shieldHealth == 25, "Missing protected health sequence");
            require(late || respawned, "Missing the restored 100 HP after respawn");
            require(!arena || gateOpened, "Missing the destroyed gate");
            if (attacks) {
                require(!arena || segmentConfirmed, "Driver missed segment contact confirmation");
                require(hitConfirmed, "Driver missed damage confirmation");
                if (!moving) require(missConfirmed, "No miss reported when contacting an inactive vehicle");
            }
            if (moving) {
                require((late || moved.all()) && match.remainingTicks == 0 && target.life == 1 &&
                            target.health == 100 && target.respawnTicks == 0,
                        "Team two did not retain its lead until timeout after the respawn");
            } else {
                require(match.remainingTicks > 0 && target.health == 0 && target.life == 1,
                        "The final kill did not finish combat before timeout");
            }
        }
        if (!finishedTick) {
            finishedTick = frame.tick;
        }
        if (frame.tick - *finishedTick >= second && (!attacks || postMatchInputs >= 2)) {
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
    require(argc == 5 || impaired,
            "Usage: kinetik-tdm-client <package> <endpoint> <seat|watch> <combat|shield|draw|hud|full|moving|bots|teams> [impaired]");
    const auto endpoint = asciiArgument(argv[2]);
    const auto role = asciiArgument(argv[3]);
    const auto scenario = asciiArgument(argv[4]);
    const bool liveObserver = role == "watch";
    NetworkId seat{};
    if (!liveObserver) {
        require(role.size() == 1 || scenario == "full", "Invalid TDM seat length");
        const auto end = role.data() + role.size();
        const auto [pos, error] = std::from_chars(role.data(), end, seat);
        require(error == std::errc{} && pos == end, "Invalid TDM seat");
    }
    require((seat <= fullSeats && scenario == "full") ||
                (seat <= 2 && (scenario == "combat" || scenario == "shield" || scenario == "draw" || scenario == "moving")) ||
                (seat == 1 && scenario == "hud") || (!seat && (scenario == "bots" || scenario == "teams")),
            "Unknown TDM seat or scenario");
    run(std::filesystem::path{argv[1]}, endpoint.c_str(), seat, scenario, liveObserver, impaired);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
