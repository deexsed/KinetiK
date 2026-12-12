#include "impairment.hpp"

#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/network/replication.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {

using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

void run(const std::filesystem::path& directory, const char* endpoint, std::string_view role, bool impaired)
{
    const bool reconnect = role == "reconnect";
    const bool driver = role == "driver" || reconnect;
    const bool late = role == "late" || reconnect;
    if (!driver && !late && role != "observer") {
        throw std::invalid_argument{"Expected driver, observer, late or reconnect"};
    }
    const auto map = kinetik::serialization::readMapPackage(directory / "manifest.kmap");
    const Roster roster{map};
    const auto barrier = std::ranges::find_if(map.bodies, [](const auto& body) { return body.segment.has_value(); });
    if (map.target != kinetik::serialization::MapTarget::client || !roster.seat || barrier == map.bodies.end()) {
        throw std::runtime_error{"Expected a client package with a kinematic seat and a destructible barrier"};
    }

    Client client{map, endpoint, driver ? roster.seat : 0U};
    if (impaired) {
        test::enableImpairment();
    }
    const auto timeout = Clock::now() + 20s;
    // Keep all peers present across the first 5 s GNS rate sample on the load map.
    const auto interactionDelay = roster.actors.size() == maxActors ? 6500ms : 2500ms;
    std::optional<Clock::time_point> started;
    std::optional<std::uint64_t> blockedSince;
    std::optional<std::uint64_t> stoppedSince;
    bool blocked = false;
    bool interacted = false;
    bool braking = false;
    std::uint64_t previous = 0;
    while (Clock::now() < timeout) {
        const bool interact = driver && !reconnect && !interacted && started && Clock::now() - *started >= interactionDelay;
        if (interact && !blocked) {
            throw std::runtime_error{"Driver did not stop against the intact barrier before interaction"};
        }
        // A returning driver must see the restored state before moving back through the passage.
        const float axis = reconnect ? -1.0F : 1.0F;
        client.update({.throttle = driver && started && !braking ? axis : 0.0F, .interact = interact});
        interacted |= interact;
        std::this_thread::sleep_for(2ms);
        if (!client.ready()) {
            continue;
        }
        const auto& frame = client.latest();
        if (previous == frame.sequence) {
            continue;
        }
        previous = frame.sequence;
        const auto seat = std::ranges::find(frame.actors, roster.seat, &Actor::id);
        if (seat == frame.actors.end()) {
            throw std::runtime_error{"Authority omitted the kinematic actor"};
        }
        const auto x = seat->position[0];
        const bool open = client.destroyed(barrier->entityId);
        if (!started) {
            started = Clock::now();
            if (late != open || (late && (x <= 1.5F || !frame.generation))) {
                throw std::runtime_error{"First playable snapshot did not include the expected barrier and actor state"};
            }
            if (reconnect && (frame.processed != 0 || std::abs(seat->velocity[0]) > 0.001F)) {
                throw std::runtime_error{"Returning driver inherited input history or motion from a previous connection"};
            }
            std::cout << "role=" << role << " ready=1 generation=" << client.generation()
                      << " tick=" << frame.tick << " x=" << x << std::endl;
        }
        if (client.generation() != (open ? 1u : 0u) || frame.generation > client.generation()) {
            throw std::runtime_error{"Destruction, reliable generation and snapshot disagree"};
        }
        if (!frame.generation) {
            // The two half extents are 0.5 m and 0.25 m. One tick advances the seat by 5 cm.
            if (x > -0.745F) {
                throw std::runtime_error{"Authority advanced the actor through an intact barrier"};
            }
            if (x >= -0.81F && std::abs(seat->velocity[0]) <= 0.001F) {
                if (!blockedSince) {
                    blockedSince = frame.tick;
                }
                blocked = frame.tick - *blockedSince >= 12;
            } else {
                blockedSince.reset();
            }
            continue;
        }
        if (!open || (!late && (!blocked || (driver && !interacted)))) {
            throw std::runtime_error{"Barrier opened before the expected stop and interaction"};
        }
        const float progress = x * axis;
        if (driver && progress >= 2.0F) {
            braking = true;
        }
        if (progress <= 1.5F || (driver && (!braking || !frame.processed)) || std::abs(seat->velocity[0]) > 0.001F) {
            stoppedSince.reset();
            continue;
        }
        if (!stoppedSince) {
            stoppedSince = frame.tick;
        }
        if (frame.tick - *stoppedSince >= 12) {
            const auto diagnostics = client.diagnostics();
            if (!client.leave()) {
                throw std::runtime_error{"Server failed to close the session after Leave"};
            }
            std::cout << "role=" << role << " blocked=" << blocked << " destroyed=" << open
                      << " stopped_x=" << x << " " << diagnostics
                      << " result=passed\n";
            return;
        }
    }
    throw std::runtime_error{"Timed out waiting for authoritative passage and stop: " + client.diagnostics()};
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    using kinetik::network::asciiArgument;
    if ((argc != 4 && argc != 5) || (argc == 5 && asciiArgument(argv[4]) != "impaired")) {
        throw std::invalid_argument{"Usage: session-client <package> <endpoint> <driver|observer|late|reconnect> [impaired]"};
    }
    const auto endpoint = asciiArgument(argv[2]);
    run(std::filesystem::path{argv[1]}, endpoint.c_str(), asciiArgument(argv[3]), argc == 5);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
