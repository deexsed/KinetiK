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

void verifyRejection(const char* endpoint, const serialization::MapPackage& map, std::string_view mode)
{
    const bool overload = mode == "overload";
    const bool testInput = overload || mode == "unauthorized";
    const bool silent = mode == "silent";
    const bool occupied = mode == "occupied";
    const bool occupiedVehicle = mode == "occupied-vehicle";
    const bool staticVehicle = mode == "static-vehicle";
    if (!occupiedVehicle && !staticVehicle && !testInput && !silent && !occupied && mode != "malformed" && mode != "protocol" && mode != "content") {
        throw std::invalid_argument{"Expected malformed, protocol, content, unauthorized, overload, silent, occupied, occupied-vehicle or static-vehicle"};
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
              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << '\n';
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
    verifyRejection(endpoint.c_str(), map, kinetik::network::asciiArgument(argv[3]));
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
