#include "session_peers.hpp"
#include "loopback.hpp"

#include <steam/isteamnetworkingutils.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace kinetik;
using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = core::MonotonicClock;

void require(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error{reason};
}

std::vector<std::byte> update(std::uint64_t generation)
{
    serialization::DestructionState state{};
    state.map.front() = state.revision.front() = std::byte{1};
    state.tick = core::SimulationTicks{generation};
    for (unsigned i = 1; i <= 800; ++i) {
        core::Uuid id{};
        id[14] = std::byte(i >> 8);
        id[15] = std::byte(i & 255);
        state.segments.push_back({id, i <= generation ? 0u : 1u});
    }
    return encode(Destruction{generation, serialization::encodeDestructionState(state)});
}

void checkInputWindows()
{
    server::Peer peer{};
    // Drain one second of queued traffic without advancing the application clock.
    for (int i = 0; i < 60; ++i) {
        require(peer.admitInput(i * 16667us), "Backlogged input counted as a burst");
    }
    for (int i = 0; i < 32; ++i) {
        require(peer.admitInput(2s), "Valid burst rejected");
    }
    require(!peer.admitInput(2s + 99999us), "Input limit exceeded before the window ended");
    require(!peer.admitInput(1s), "Older receipt reset the input window");
    require(peer.admitInput(2100ms), "Next input window did not open at 100 ms");
}

void serve(Transport& transport)
{
    checkInputWindows();
    std::cout << test::bindLoopback(transport) << std::endl;
    const auto deadline = Clock::now() + 8s;
    const std::array<game::SeatId, 2> seats{1, 2};
    game::TeamDeathmatch match{game::MatchConfig::parse("60,2,1"), seats};
    server::Peers peers;
    std::array<Connection, 2> connections{};
    while (peers.size() < 2 && Clock::now() < deadline) {
        transport.pump([&](Received packet) {
            require(packet.receivedAt > 0us, "Missing transport receipt timestamp");
            const auto message = decode(packet.bytes);
            const auto* hello = message ? std::get_if<Hello>(&*message) : nullptr;
            require(hello && packet.reliable && (hello->seat == 1 || hello->seat == 2), "Invalid probe hello");
            connections.at(hello->seat - 1) = packet.connection;
            transport.authorize(packet.connection);
            auto& peer = peers.try_emplace(packet.connection, hello->seat, true).first->second;
            peer.driver.queue.receive({{{1, {.throttle = 1}, activeInputEpoch(0)}}}, activeInputEpoch(0));
        });
        std::this_thread::sleep_for(2ms);
    }
    const auto [slow, healthy] = connections;
    require(transport.connected(slow) && transport.connected(healthy), "Missing probe client");
    match.start();
    // One update fits in 20 KiB. Two outstanding updates cannot fit at 1 KiB/s.
    auto* utils = SteamNetworkingUtils();
    require(utils->SetConnectionConfigValueInt32(slow, k_ESteamNetworkingConfig_SendRateMin, 1024) &&
            utils->SetConnectionConfigValueInt32(slow, k_ESteamNetworkingConfig_SendRateMax, 1024) &&
            utils->SetConnectionConfigValueInt32(slow, k_ESteamNetworkingConfig_SendBufferSize, 20 * 1024),
            "Cannot limit the slow connection");
    const auto first = update(1);
    const auto second = update(2);
    server::broadcastDestruction(peers, transport, first);
    require(peers.size() == 2 && transport.stats(slow).value().pendingReliableBytes > 4096,
            "First update did not leave a backlog");
    server::broadcastDestruction(peers, transport, second);
    require(!transport.owns(slow) && transport.owns(healthy) && transport.diagnostics().failedSends == 1 &&
            peers.size() == 1 && peers.contains(healthy), "Overflow did not remove exactly the slow peer");

    // Resolve a catch-up tick before any pump can clean up a disconnected peer.
    std::array<server::SeatCommand, 2> commands{{{1, server::driverFor(peers, 1)}, {2, server::driverFor(peers, 2)}}};
    auto order = server::contactOrder({});
    server::resolveControls(commands, &match, order, [](const auto&...) { throw std::runtime_error{"Unexpected interaction"}; });
    require(commands[0].control == physics::VehicleControl{.brake = 1} && commands[1].control.throttle == 1,
            "Lost healthy controls or consumed disconnected driver's input");

    bool confirmed{};
    while (!confirmed && Clock::now() < deadline) {
        transport.pump([&](Received packet) {
            const auto message = decode(packet.bytes);
            require(packet.connection == healthy && packet.reliable && message && std::holds_alternative<Leave>(*message),
                    "Unexpected completion message");
            confirmed = true;
        });
        std::this_thread::sleep_for(2ms);
    }
    require(confirmed, "Healthy client did not acknowledge both updates");
    transport.close(healthy, "complete", false, CloseCode::sessionLeft);
}

void connectProbe(Transport& transport, bool slow)
{
    std::string endpoint;
    require(bool(std::cin >> endpoint) && endpoint.starts_with("127.0.0.1:"), "Missing loopback endpoint");
    if (slow) std::cout << endpoint << std::endl;
    const auto id = transport.connect(parseEndpoint(endpoint.c_str()));
    const auto deadline = Clock::now() + 9s;
    bool sent{};
    unsigned count{};
    while (transport.owns(id) && Clock::now() < deadline) {
        transport.pump([&](Received packet) {
            ++count;
            require(packet.reliable && count <= 2 && std::ranges::equal(packet.bytes, update(count)),
                    "Incorrect update contents or order");
            if (count == 2) require(transport.send(id, encode(Leave{}), true), "Cannot acknowledge delivery");
        });
        if (!sent && transport.connected(id)) {
            Hello hello{};
            hello.map.front() = hello.revision.front() = std::byte{1};
            hello.seat = slow ? 1 : 2;
            sent = transport.send(id, encode(hello), true);
            require(sent, "Cannot send hello");
        }
        std::this_thread::sleep_for(2ms);
    }
    const auto close = transport.diagnostics().lastPeerClose;
    const auto expected = slow ? CloseCode::generic : CloseCode::sessionLeft;
    require(close && close->connection == id && close->code == static_cast<int>(expected) &&
            (slow ? count < 2 : count == 2), "Incorrect delivery or close status");
}
} // namespace

int main(int argc, char** argv) try
{
    require(argc == 2, "Expected a probe role");
    Transport transport;
    const std::string_view role{argv[1]};
    if (role == "server") serve(transport);
    else if (role == "slow" || role == "healthy") connectProbe(transport, role == "slow");
    else throw std::invalid_argument{"Invalid probe role"};
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
