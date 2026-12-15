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
    const auto kind = seat % 2 ? physics::VehicleKind::tracked : physics::VehicleKind::wheeled;
    float startX{}, startZ{};
    enum class Maneuver { left, right, center, complete };
    auto maneuver = Maneuver::left;
    float left{}, right{};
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
            startX = vehicle.position[0];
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
            if (maneuver != Maneuver::complete) {
                throw std::runtime_error{"Slalom incomplete before first reversal"};
            }
            reversing = true;
        } else if (z > (front ? -6.f : startZ)) {
            reversing = false;
        }
        control.brake = 0;
        control.throttle = reversing ? -0.45f : 0.45f;
        control.interact = front && !client.destroyed(map.entityIds[drivers + seat - 1]);
        if (vehicle.vehicle->kind != kind) {
            throw std::runtime_error{"Incorrect benchmark chassis"};
        }
        const float offset = vehicle.position[0] - startX;
        const auto& [x, y, axisZ, w] = vehicle.rotation;
        // Project local -Z onto world X. Positive steering turns right while advancing.
        const float forwardX = -2 * (x * axisZ + y * w);
        if (broken == gates && !reversing && vehicle.velocity[2] < -0.5f) {
            if (maneuver == Maneuver::left && offset < -0.30f && forwardX < -0.08f && vehicle.velocity[0] < -0.25f) {
                left = offset;
                maneuver = Maneuver::right;
            } else if (maneuver == Maneuver::right && offset > 0.30f && forwardX > 0.08f && vehicle.velocity[0] > 0.25f) {
                right = offset;
                maneuver = Maneuver::center;
            } else if (maneuver == Maneuver::center && std::abs(offset) < 0.20f &&
                       std::abs(forwardX) < 0.10f && std::abs(vehicle.velocity[0]) < 0.35f) {
                maneuver = Maneuver::complete;
                std::cout << "seat=" << seat << " left_m=" << left << " right_m=" << right
                          << " centered_m=" << offset << " lateral_mps=" << vehicle.velocity[0]
                          << " slalom=1 tick=" << frame.tick << std::endl;
            }
        }
        // Both controllers reverse their steering response when backing up.
        float target{};
        if (broken == gates && !reversing) {
            if (maneuver == Maneuver::left) target = -0.65f;
            if (maneuver == Maneuver::right) target = 0.65f;
        }
        // Unwind steering before crossing the centerline. The chassis still
        // moves sideways while it turns back toward the lane direction.
        constexpr float lookAheadSeconds = 0.20f;
        const float predicted = offset + (target == 0 ? lookAheadSeconds * vehicle.velocity[0] : 0.f);
        const float desired = std::clamp((target - predicted) * 0.6f, -0.32f, 0.32f);
        const float travelX = reversing ? -forwardX : forwardX;
        control.steering = std::clamp(4.f * (desired - travelX), -1.f, 1.f);
        moved |= std::abs(z - startZ) > 0.25f && std::abs(vehicle.velocity[2]) > 0.5f;
        if (!reported && moved && broken == gates) {
            reported = true;
            std::cout << "moved=1 destroyed=" << broken << " first_snapshot_tick=" << firstBreak
                      << " last_snapshot_tick=" << lastBreak << std::endl;
        }
        if (std::filesystem::exists(signals / "stop")) {
            if (!reported || maneuver != Maneuver::complete || lastBreak - firstBreak > 60 || !client.leave()) {
                throw std::runtime_error{"Missing movement, slalom, gate burst or clean disconnect"};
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
