#include <kinetik/serialization/map_package.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/network/transport.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {
using namespace kinetik;
using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = core::MonotonicClock;

std::string bindLoopback(Transport& transport)
{
    // GNS requires an explicit nonzero listen port.
    std::random_device random;
    std::uniform_int_distribution<unsigned> ports{30000, 49000};
    for (unsigned attempt = 0;; ++attempt) {
        SteamNetworkingIPAddr local{};
        local.SetIPv4(0x7f000001, static_cast<std::uint16_t>(ports(random)));
        try {
            return transport.listen(local);
        } catch (const std::runtime_error&) {
            if (attempt == 7) throw;
        }
    }
}

void serve(const serialization::MapPackage& map, bool accept)
{
    Transport transport;
    std::cout << bindLoopback(transport) << std::endl;
    const auto deadline = Clock::now() + 6s;
    bool left{};
    while (!left && Clock::now() < deadline) {
        transport.pump([&](Received packet) {
            const auto message = decode(packet.bytes);
            if (!message || !packet.reliable) throw std::runtime_error{"Invalid probe request"};
            const auto id = packet.connection;
            if (std::holds_alternative<Hello>(*message)) {
                const auto state = serialization::encodeDestructionState({map.mapId, map.revision, {}, {}});
                if (!transport.send(id, encode(Welcome{0, 0, state}), true)) throw std::runtime_error{"Welcome failed"};
            } else if (std::holds_alternative<Ready>(*message)) {
                transport.authorize(id);
                if (!transport.send(id, encode(Snapshot{1, 1}), false)) throw std::runtime_error{"Snapshot failed"};
            } else if (std::holds_alternative<Leave>(*message)) {
                // Both responses use the same diagnostic text. Only the code is authoritative.
                transport.close(id, "session left", false, accept ? CloseCode::sessionLeft : CloseCode::generic);
                left = true;
            } else {
                throw std::runtime_error{"Unexpected probe request"};
            }
        });
        std::this_thread::sleep_for(2ms);
    }
    if (!left) throw std::runtime_error{"Missing Leave"};
}

void observe(const serialization::MapPackage& map, bool accept)
{
    std::string endpoint;
    if (!(std::cin >> endpoint) || !endpoint.starts_with("127.0.0.1:")) throw std::runtime_error{"No local server"};
    Client client{map, endpoint.c_str(), 0};
    const auto deadline = Clock::now() + 5s;
    while (!client.ready() && Clock::now() < deadline) {
        client.update({});
        std::this_thread::sleep_for(2ms);
    }
    if (!client.ready()) throw std::runtime_error{"Observer did not join"};
    if (client.leave() != accept) throw std::runtime_error{accept ? "Missing departure confirmation" :
                                                                  "Unrelated close confirmed departure"};
}
} // namespace

int main(int argc, char** argv) try
{
    if (argc != 3) throw std::invalid_argument{"Expected probe role and mode"};
    const bool accept = std::string_view{argv[2]} == "accept";
    serialization::MapPackage map{};
    map.target = serialization::MapTarget::client;
    map.mapId.front() = map.revision.front() = std::byte{1};
    if (std::string_view{argv[1]} == "server") serve(map, accept);
    else observe(map, accept);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
