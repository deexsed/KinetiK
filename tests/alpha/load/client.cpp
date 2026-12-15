#include "../../../game/bots/depot_driver.hpp"
#include <kinetik/game/lineup.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/serialization/kpak.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

int main(int argc, char** argv) try
{
    using namespace kinetik;
    using namespace std::chrono_literals;
    if (argc != 5) throw std::invalid_argument{"Expected depot directory, endpoint, seat and barrier file"};
    const std::filesystem::path dir{argv[1]};
    const std::string_view number{argv[3]};
    const auto end = number.data() + number.size();
    network::NetworkId seat{};
    const auto [last, ec] = std::from_chars(number.data(), end, seat);
    if (ec != std::errc{} || last != end || seat == 0 || seat > network::maxActors) {
        throw std::invalid_argument{"Invalid load-test seat"};
    }
    const serialization::MapSource source{dir / "windows-client.kpak", serialization::MapTarget::client};
    const auto& map = source.manifest();
    const auto lineup = game::loadLineup(dir / "lineup.json", map);
    const auto& profile = lineup.driver(map, seat);
    constexpr unsigned gates = 8;
    if (lineup.vehicles.size() != network::maxActors || map.entityIds.size() < network::maxActors + gates) {
        throw std::invalid_argument{"Incompatible depot profile"};
    }
    network::Client client{map, argv[2], seat, {lineup.sessionRevision, profile.tuning.maxSpeed}};
    physics::VehicleControl control{.brake = 1};
    const auto deadline = core::MonotonicClock::now() + 420s;
    const bool rear = seat > 16;
    game::DepotDriver driver;
    bool running{};
    std::uint64_t previous{};
    float distance{};
    unsigned broken{}, frames{};
    while (core::MonotonicClock::now() < deadline) {
        client.update(control);
        control.interact = false;
        std::this_thread::sleep_for(4ms);
        const auto& frame = client.latest();
        if (!client.ready() || !frame.sequence || frame.sequence == previous || frame.generation != client.generation()) continue;
        previous = frame.sequence;
        if (!frame.match || frame.actors.size() != network::maxActors) throw std::runtime_error{"Invalid roster"};
        const auto& actor = frame.actors.at(seat - 1);
        if (!actor.participant || actor.id != seat || !actor.vehicle || actor.vehicle->kind != profile.tuning.kind) {
            throw std::runtime_error{"Invalid player assignment"};
        }
        if (frame.match->phase == network::MatchPhase::waiting) continue;
        if (broken != gates) {
            broken = 0;
            for (unsigned i = 0; i < gates; ++i) broken += client.destroyed(map.entityIds[network::maxActors + i]);
        }
        if (frame.match->phase == network::MatchPhase::finished) {
            if (!running || broken != gates || distance < 1 || !frame.processed || frame.match->remainingTicks) {
                throw std::runtime_error{"Load client missed movement, destruction or time limit"};
            }
            const auto correction = client.correctionP95();
            if (!client.leave()) throw std::runtime_error{"Missing leave confirmation"};
            std::cout << "seat=" << seat << " frames=" << frames << " broken=" << broken
                      << " distance=" << distance << " correction_p95_m=" << correction << std::endl;
            return EXIT_SUCCESS;
        }
        if (!running) {
            // The harness publishes one barrier for all matches after warmup.
            if (!std::filesystem::exists(argv[4])) continue;
            running = true;
        }
        ++frames;
        const float z = actor.position[2] * (seat % 2 ? 1.f : -1.f);
        distance = std::max(distance, (rear ? 23.f : 15.f) - z);
        if (broken != gates) {
            // Only one vehicle per lane requests a normal action against its gate.
            if (!rear && seat % 2 && !client.destroyed(map.entityIds[network::maxActors + seat / 2])) {
                control.interact = true;
            }
            continue;
        }
        control = driver.drive(frame, seat);
    }
    throw std::runtime_error{"Load client deadline exceeded"};
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
