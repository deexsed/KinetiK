#include "../../../game/bots/depot_driver.hpp"
#include "impairment.hpp"
#include <kinetik/game/lineup.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/serialization/kpak.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
// GNS 1.6.1 reports per-fragment offsets before reassembly. Keep only
// the message number and byte range, never the address or packet bytes.
void recordFragment(ESteamNetworkingSocketsDebugOutputType, const char* line) noexcept
{
    std::string_view text{line};
    constexpr std::string_view marker{"] RX msg "};
    const auto start = text.find(marker);
    if (start == text.npos) return;
    text.remove_prefix(start + marker.size());
    const auto read = [&](unsigned& value, std::string_view delimiter) {
        const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{}) return false;
        text.remove_prefix(ptr - text.data());
        if (!text.starts_with(delimiter)) return false;
        text.remove_prefix(delimiter.size());
        return true;
    };
    unsigned id{}, offset{}, size{};
    if (read(id, " offset ") && read(offset, "+") && read(size, "=")) {
        std::printf("fragment=%u offset=%u size=%u\n", id, offset, size);
    }
}
}

int main(int argc, char** argv) try
{
    using namespace kinetik;
    using namespace std::chrono_literals;
    const bool impaired = argc == 6 && std::string_view{argv[5]} == "impaired";
    const bool trace = impaired || (argc == 6 && std::string_view{argv[5]} == "trace");
    if (argc != 5 && !trace) {
        throw std::invalid_argument{"Expected depot directory, endpoint, seat, barrier and optional impaired/trace"};
    }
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
    if (impaired) network::test::enableImpairment();
    if (trace) {
        auto* utils = SteamNetworkingUtils();
        constexpr auto level = k_ESteamNetworkingSocketsDebugOutputType_Debug;
        utils->SetDebugOutputFunction(level, recordFragment);
        if (!utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_LogLevel_PacketDecode, level)) {
            throw std::runtime_error{"Cannot enable GNS fragment tracing"};
        }
    }
    physics::VehicleControl control{.brake = 1};
    const auto deadline = core::MonotonicClock::now() + 420s;
    const bool rear = seat > 16;
    game::DepotDriver driver;
    bool running{};
    std::uint64_t previous{};
    float distance{};
    unsigned broken{}, frames{};
    std::chrono::nanoseconds observed{};
    while (core::MonotonicClock::now() < deadline) {
        client.update(control);
        if (broken != gates && client.generation()) {
            broken = 0;
            for (unsigned i = 0; i < gates; ++i) broken += client.destroyed(map.entityIds[network::maxActors + i]);
            if (broken == gates) {
                observed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    core::MonotonicClock::now().time_since_epoch());
            }
        }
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
        if (frame.match->phase == network::MatchPhase::finished) {
            if (!running || broken != gates || distance < 1 || !frame.processed || frame.match->remainingTicks) {
                throw std::runtime_error{"Load client missed movement, destruction or time limit"};
            }
            const auto diagnostics = client.diagnostics();
            if (!client.leave()) throw std::runtime_error{"Missing leave confirmation"};
            std::cout << "seat=" << seat << " frames=" << frames << " broken=" << broken
                      << " distance=" << distance << " observed_ns=" << observed.count()
                      << ' ' << diagnostics << std::endl;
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
