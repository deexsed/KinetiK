#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/network/replication.hpp>
#include <kinetik/network/transport.hpp>
#include <kinetik/serialization/map_package.hpp>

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

static_assert(observerCapacity(0) == maxTransportPeers);
static_assert(observerCapacity(1) == maxTransportPeers - 1);
static_assert(observerCapacity(2) == maxTransportPeers - 2);
static_assert(observerCapacity(maxActors) == maxTransportPeers - maxActors);
static_assert(observerCapacity(maxTransportPeers) == 0);
static_assert(observerCapacity(maxTransportPeers + 1) == 0);

void verifyReservedSeats(const char* endpoint, const serialization::MapPackage& map, bool observer)
{
    Client client{map, endpoint, observer ? 0u : 1u};
    const auto deadline = core::MonotonicClock::now() + (observer ? 120s : 10s);
    bool admitted = false;
    while (core::MonotonicClock::now() < deadline) {
        client.update({});
        if (client.ready()) {
            const auto& snapshot = client.latest();
            if (!snapshot.match) {
                throw std::runtime_error{"Expected an authoritative TDM snapshot"};
            }
            if (observer) {
                if (snapshot.processed != 0 || (!admitted && snapshot.match->phase != MatchPhase::waiting)) {
                    throw std::runtime_error{"Observer occupied a player seat or started the match"};
                }
                if (!admitted) {
                    admitted = true;
                    std::cout << "observer=ready" << std::endl;
                }
            } else {
                const auto& match = *snapshot.match;
                if (snapshot.processed != 0 || match.phase != MatchPhase::finished || match.remainingTicks != 0 ||
                    match.scores[0] != 0 || match.scores[1] != 0) {
                    throw std::runtime_error{"Reconnected player did not receive the final draw with a fresh input queue"};
                }
                if (!client.leave()) {
                    throw std::runtime_error{"Server did not release the reconnected player"};
                }
                std::cout << "reconnect=ready score=0:0 result=passed\n";
                return;
            }
        }
        std::this_thread::sleep_for(10ms);
    }
    throw std::runtime_error{"TDM capacity probe timed out: " + client.diagnostics()};
}

void verifyLiveRejoin(const char* endpoint, const serialization::MapPackage& map)
{
    using Clock = core::MonotonicClock;
    const auto deadline = Clock::now() + 18s;
    std::uint64_t departureTick{};
    std::uint32_t remaining{};
    for (const bool returning : {false, true}) {
        Client client{map, endpoint, 1};
        bool playing = false;
        auto nextContact = Clock::now();
        while (Clock::now() < deadline) {
            const auto now = Clock::now();
            const bool interact = playing && now >= nextContact;
            if (interact) nextContact = now + 350ms;
            client.update({.interact = interact});
            std::this_thread::sleep_for(2ms);
            if (!client.ready()) continue;
            const auto& frame = client.latest();
            if (!frame.match || frame.actors.size() != 2 || frame.actors[0].id != 1 || frame.actors[1].id != 2 ||
                !frame.actors[0].participant || !frame.actors[1].participant) {
                throw std::runtime_error{"Rejoin lost the two-seat roster"};
            }
            const auto& match = *frame.match;
            const auto& driver = *frame.actors[0].participant;
            const auto& target = *frame.actors[1].participant;
            if (driver.team != 0 || driver.health != 100 || target.team != 1 || match.scores[1] != 0) {
                throw std::runtime_error{"Unexpected driver state or team assignment"};
            }
            if (returning && !playing) {
                if (match.phase != MatchPhase::playing || match.scores[0] != 1 || target.health != 50 ||
                    target.life != 1 || frame.processed != 0 || match.feedback != ContactFeedback::none ||
                    frame.generation != 1 || !client.destroyed(map.entityIds.at(2)) ||
                    frame.tick <= departureTick || match.remainingTicks >= remaining ||
                    frame.tick - departureTick != remaining - match.remainingTicks) {
                    throw std::runtime_error{"Rejoin reset the match, paused its clock or inherited private input state"};
                }
            }
            if (match.phase == MatchPhase::waiting && !playing) continue;
            if (match.phase == MatchPhase::finished) {
                if (!returning || match.scores[0] != 2 || !frame.processed || target.health || target.life != 1 ||
                    !client.leave()) {
                    throw std::runtime_error{"Rejoined driver did not finish the same match"};
                }
                std::cout << "reconnect=playing score=2:0 result=passed\n";
                return;
            }
            if (match.phase != MatchPhase::playing) throw std::runtime_error{"Unexpected match restart"};
            playing = true;
            if (!returning && match.scores[0] == 1 && target.life == 1 && target.health == 50) {
                departureTick = frame.tick;
                remaining = match.remainingTicks;
                if (!frame.processed || match.feedback != ContactFeedback::hit || !client.leave()) {
                    throw std::runtime_error{"Expected an acknowledged contact and confirmed departure"};
                }
                break;
            }
        }
        if (!departureTick) break;
    }
    throw std::runtime_error{"Timed out testing a live seat transfer"};
}

void verifyRejection(const char* endpoint, const serialization::MapPackage& map, std::string_view mode)
{
    const bool overload = mode == "overload";
    const bool testInput = overload || mode == "unauthorized";
    const bool silent = mode == "silent";
    const bool occupied = mode == "occupied";
    const bool occupiedVehicle = mode == "occupied-vehicle";
    const bool staticVehicle = mode == "static-vehicle";
    const bool observerFull = mode == "observer-full";
    if (!occupiedVehicle && !staticVehicle && !testInput && !silent && !occupied && !observerFull &&
        mode != "malformed" && mode != "protocol" && mode != "content") {
        throw std::invalid_argument{"Expected malformed, protocol, content, unauthorized, overload, silent, occupied, "
                                    "occupied-vehicle, static-vehicle or observer-full"};
    }
    if (map.target != serialization::MapTarget::client) {
        throw std::invalid_argument{"Expected a client package"};
    }
    Hello hello{map.mapId, map.revision, (overload || occupied) ? Roster{map}.seat : 0U};
    if (occupiedVehicle || staticVehicle) {
        hello.seat = occupiedVehicle ? 1U : 3U;
    }
    if (mode == "content") {
        hello.revision.front() ^= std::byte{1};
    }
    auto bytes = encode(hello);
    if (mode == "malformed") {
        bytes.pop_back();
    } else if (mode == "protocol") {
        bytes.at(4) ^= std::byte{1}; // Version byte following KNET.
    }

    Transport transport;
    const auto peer = transport.connect(parseEndpoint(endpoint));
    const auto deadline = core::MonotonicClock::now() + 10s;
    std::optional<core::MonotonicClock::time_point> connectedAt;
    bool ready = false;
    unsigned inputs = 0;
    while (core::MonotonicClock::now() < deadline && transport.owns(peer)) {
        transport.pump([&](Received received) {
            const auto message = decode(received.bytes);
            if (!connectedAt || !testInput || !message || reliable(*message) != received.reliable) {
                throw std::runtime_error{"Unexpected server response during rejection test"};
            }
            if (const auto* welcome = std::get_if<Welcome>(&*message)) {
                if (ready || (welcome->controlled != 0) != overload) {
                    throw std::runtime_error{"Server admitted an unexpected role"};
                }
                static_cast<void>(serialization::decodeDestructionState(welcome->destruction, map));
                ready = transport.send(peer, encode(Ready{}), true);
                if (!ready) {
                    throw std::runtime_error{"Failed to queue Ready"};
                }
            } else if (ready && inputs == 0 && std::holds_alternative<Snapshot>(*message)) {
                // A post-Ready snapshot confirms that input cannot race session admission.
                const auto count = overload ? 80u : 1u;
                for (unsigned sequence = 1; sequence <= count; ++sequence) {
                    const Input input{{Command{sequence, {}}}};
                    if (transport.send(peer, encode(input), false)) {
                        ++inputs;
                    }
                }
                if (inputs <= (overload ? 32u : 0u)) {
                    throw std::runtime_error{"Not enough test input reached the outgoing queue"};
                }
            }
        });
        if (!connectedAt && transport.connected(peer)) {
            connectedAt = core::MonotonicClock::now();
            if (!silent && !transport.send(peer, bytes, true)) {
                throw std::runtime_error{"Failed to queue test handshake"};
            }
        }
        std::this_thread::sleep_for(1ms);
    }
    if (!connectedAt || (testInput && !inputs) || transport.owns(peer) || transport.diagnostics().closedByPeer != 1) {
        throw std::runtime_error{"Server did not explicitly close the tested session"};
    }
    const auto elapsed = core::MonotonicClock::now() - *connectedAt;
    if (silent && (elapsed < authorizationTimeout - 250ms || elapsed > authorizationTimeout + 1s)) {
        throw std::runtime_error{"Missing Hello did not trigger the session admission deadline"};
    }
    if (!silent && elapsed >= authorizationTimeout - 250ms) {
        throw std::runtime_error{"Rejection was not distinguishable from an admission timeout"};
    }
    std::cout << "mode=" << mode << " inputs_queued=" << inputs << " closed_by_peer=1 elapsed_ms="
              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    if (observerFull) {
        std::cout << " result=passed";
    }
    std::cout << '\n';
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc != 4) {
        throw std::invalid_argument{"Usage: kinetik-invalid-client <endpoint> <client package directory> <mode>"};
    }
    const auto map = kinetik::serialization::readMapPackage(std::filesystem::path{argv[2]} / "manifest.kmap");
    const auto endpoint = kinetik::network::asciiArgument(argv[1]);
    const auto mode = kinetik::network::asciiArgument(argv[3]);
    if (mode == "reconnect-playing") {
        verifyLiveRejoin(endpoint.c_str(), map);
    } else if (mode == "hold-observer" || mode == "reconnect-finished") {
        verifyReservedSeats(endpoint.c_str(), map, mode == "hold-observer");
    } else {
        verifyRejection(endpoint.c_str(), map, mode);
    }
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
