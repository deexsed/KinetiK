#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

using namespace kinetik;
using namespace std::chrono_literals;

// Only the orchestrator writes start and stop, in a fresh directory per run.
// No target coordinates or damage requests are sent outside regular vehicle input.
void drive(const std::filesystem::path& package, const std::string& endpoint, network::NetworkId seat,
           const std::filesystem::path& signals)
{
    constexpr unsigned drivers = 16;
    constexpr unsigned gates = 8;
    const auto map = serialization::readMapPackage(package / "manifest.kmap");
    if (seat == 0 || seat > drivers || map.entityIds.size() < drivers + gates ||
        std::ranges::count_if(map.bodies, [](const auto& body) { return body.segment.has_value(); }) != gates) {
        throw std::invalid_argument{"Expected the 16-seat benchmark map and a valid seat"};
    }
    network::Client client{map, endpoint.c_str(), seat};
    const auto deadline = core::MonotonicClock::now() + 180s;
    std::uint64_t previous{}, firstBreak{}, lastBreak{};
    unsigned broken{};
    bool ready{}, running{}, reversing{}, moved{}, reported{};
    float startZ{};
    physics::VehicleControl control{.brake = 1};
    while (core::MonotonicClock::now() < deadline) {
        client.update(control);
        std::this_thread::sleep_for(2ms);
        const auto& frame = client.latest();
        if (!client.ready() || frame.sequence == previous || frame.generation != client.generation()) {
            continue;
        }
        previous = frame.sequence;
        if (frame.actors.size() != drivers || frame.actors[seat - 1].id != seat ||
            !std::ranges::all_of(frame.actors, [](const auto& actor) { return actor.vehicle.has_value(); })) {
            throw std::runtime_error{"Expected 16 authoritative vehicle poses"};
        }
        const auto& vehicle = frame.actors[seat - 1];
        if (!ready) {
            if (frame.generation) {
                throw std::runtime_error{"Destruction before the starting grid was ready"};
            }
            if (!frame.processed) {
                continue;
            }
            ready = true;
            startZ = vehicle.position[2];
            std::cout << "seat=" << seat << " ready=1 tick=" << frame.tick << std::endl;
        }
        if (!running) {
            if (!std::filesystem::exists(signals / "start")) {
                continue;
            }
            running = true;
            std::cout << "start_tick=" << frame.tick << std::endl;
        }
        if (broken < gates) {
            unsigned count{};
            for (unsigned i = 0; i < gates; ++i) {
                count += client.destroyed(map.entityIds[drivers + i]);
            }
            if (count != broken) {
                if (!firstBreak) {
                    firstBreak = frame.tick;
                }
                lastBreak = frame.tick;
                broken = count;
            }
        }
        // Front and rear rows shuttle in separate stretches of the same lanes.
        const bool front = seat <= gates;
        const float z = vehicle.position[2];
        if (z < (front ? -20.f : 2.f)) {
            reversing = true;
        } else if (z > (front ? -6.f : 12.f)) {
            reversing = false;
        }
        control.brake = 0;
        control.throttle = reversing ? -0.45f : 0.45f;
        control.interact = front && !client.destroyed(map.entityIds[drivers + seat - 1]);
        moved |= std::abs(z - startZ) > 0.25f && std::abs(vehicle.velocity[2]) > 0.5f;
        if (!reported && moved && broken == gates) {
            reported = true;
            std::cout << "moved=1 destroyed=" << broken << " first_snapshot_tick=" << firstBreak
                      << " last_snapshot_tick=" << lastBreak << std::endl;
        }
        if (std::filesystem::exists(signals / "stop")) {
            if (!reported || lastBreak - firstBreak > 60 || !client.leave()) {
                throw std::runtime_error{"Missing movement, gate burst or clean disconnect"};
            }
            std::cout << "seat=" << seat << " result=passed" << std::endl;
            return;
        }
    }
    throw std::runtime_error{"Benchmark deadline exceeded"};
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc != 5) {
        throw std::invalid_argument{"Usage: benchmark-client <package> <endpoint> <seat> <session-directory>"};
    }
    const auto value = kinetik::network::asciiArgument(argv[3]);
    kinetik::network::NetworkId seat{};
    const auto end = value.data() + value.size();
    const auto [next, error] = std::from_chars(value.data(), end, seat);
    if (error != std::errc{} || next != end) {
        throw std::invalid_argument{"Expected a decimal seat number"};
    }
    drive(argv[1], kinetik::network::asciiArgument(argv[2]), seat, argv[4]);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
