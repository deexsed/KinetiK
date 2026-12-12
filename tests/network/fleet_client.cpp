#include "impairment.hpp"

#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace {
using namespace kinetik;
using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = core::MonotonicClock;

// The two lanes in fleet.scene.json have separate destructible gates.
struct Lane {
    physics::VehicleKind kind;
    core::Uuid gate;
    std::uint64_t contactTick{};
    bool rotated{}, suspended{}, moving{}, passed{};
    float peakPitch{};

    void observe(const Actor& actor, bool open, std::uint64_t tick, bool late)
    {
        if (!actor.vehicle || actor.vehicle->kind != kind) {
            throw std::runtime_error{"Missing vehicle or incorrect chassis"};
        }
        const auto& v = *actor.vehicle;
        const auto z = actor.position[2];
        const auto& [x, y, axisZ, w] = actor.rotation;
        const auto pitch = std::asin(std::clamp(2 * (w * x - y * axisZ), -1.0f, 1.0f));
        if (z > 2.0f) {
            peakPitch = std::max(peakPitch, std::abs(pitch) * 180 / std::numbers::pi_v<float>);
        }
        rotated |= std::abs(v.turretYaw) > 0.3f;
        suspended |= v.suspensionCompression > 0.01f;
        moving |= std::abs(v.wheelAngle) > 0.1f && actor.velocity[2] < -0.5f;
        if (!open) {
            if (late || passed || z < 1.55f) {
                std::cerr << "tick=" << tick << " z=" << z << " y=" << actor.position[1]
                          << " start_pitch_deg=" << peakPitch << " pitch_deg="
                          << pitch * 180 / std::numbers::pi_v<float> << '\n';
                throw std::runtime_error{"Intact collision disagrees with lane progress"};
            }
            if (z < 2.0f && std::abs(actor.velocity[2]) < 0.3f && !contactTick) {
                contactTick = tick;
            }
        } else if (!late && (!contactTick || tick - contactTick < 12)) {
            throw std::runtime_error{"Gate opened before the observed stop"};
        } else if (z < -3.0f) {
            passed = true;
        }
    }
};

// Re-enter the stopped vehicles after the lane test. Compare the server heading
// and the displayed pose at render cadence while holding only the right key.
void stationarySteering(Client& client, NetworkId seat)
{
    const auto heading = [](const Actor& actor) {
        const auto& [x, y, z, w] = actor.rotation;
        return std::atan2(-2 * (x * z + y * w), 1 - 2 * (x * x + y * y));
    };
    const auto deadline = Clock::now() + 10s;
    bool initialized{};
    float initial{}, previous{}, backwards{}, drift{};
    float startX{}, startZ{};
    bool steered{};
    while (Clock::now() < deadline) {
        client.update({.steering = 1});
        std::this_thread::sleep_for(4ms);
        const auto& frame = client.latest();
        if (!client.ready() || !frame.sequence) {
            continue;
        }
        const auto& actor = frame.actors.at(seat - 1);
        const auto display = client.sample().at(seat - 1);
        if (!actor.vehicle || !display.vehicle || actor.id != seat || display.id != seat) {
            throw std::runtime_error{"Missing vehicle while testing stationary steering"};
        }
        if (!initialized) {
            initialized = true;
            initial = heading(actor);
            previous = heading(display);
            startX = actor.position[0];
            startZ = actor.position[2];
        }
        steered |= actor.vehicle->steering > 0.9f && display.vehicle->steering > 0.9f;
        drift = std::max(drift, std::hypot(actor.position[0] - startX, actor.position[2] - startZ));
        const float current = heading(display);
        backwards += std::max(0.0f, physics::wrapVehicleAngle(previous - current));
        previous = current;
        const float turn = physics::wrapVehicleAngle(heading(actor) - initial);
        const float shown = physics::wrapVehicleAngle(current - initial);
        if (seat == 2 && (std::abs(turn) > 0.002f || std::abs(shown) > 0.002f || drift > 0.01f)) {
            throw std::runtime_error{"Wheeled chassis pivoted without throttle"};
        }
        // Count commands consumed at the server. The first snapshot can precede
        // seat readiness and input delivery by several round trips.
        if (frame.processed >= 90) {
            std::cout << "steering_seat=" << seat << " yaw=" << turn << " shown=" << shown
                      << " reverse_yaw=" << backwards << " drift_m=" << drift << std::endl;
            if (!steered || (seat == 1 && (turn < 1.5f || shown < 1.5f || drift > 0.45f || backwards > 0.04f))) {
                throw std::runtime_error{"Stationary steering failed or displayed a turn reversal"};
            }
            std::cout << "result=passed\n";
            return;
        }
    }
    throw std::runtime_error{"Timed out testing stationary steering"};
}

void run(const std::filesystem::path& package, const char* endpoint, std::string_view role, bool impaired)
{
    const bool pivot = role == "pivot";
    const bool steer = role == "steer";
    const NetworkId seat = (pivot || role == "tracked") ? 1U : (steer || role == "wheeled") ? 2U : 0U;
    const bool late = role == "late";
    if (!seat && !late && role != "observer") {
        throw std::invalid_argument{"Unknown test role"};
    }
    const auto map = serialization::readMapPackage(package / "manifest.kmap");
    if (map.entityIds.size() < 4) {
        throw std::invalid_argument{"Expected the fleet test package"};
    }
    Lane lanes[]{{physics::VehicleKind::tracked, map.entityIds[2]}, {physics::VehicleKind::wheeled, map.entityIds[3]}};
    Client client{map, endpoint, seat};
    if (impaired) {
        test::enableImpairment();
    }
    if (pivot || steer) {
        return stationarySteering(client, seat);
    }
    const auto deadline = Clock::now() + 30s;
    std::uint64_t previous{}, stopped{};
    bool requested{}, braking{}, predicted{};
    physics::VehicleControl input{};
    while (Clock::now() < deadline) {
        client.update(input);
        input.interact = false;
        std::this_thread::sleep_for(2ms);
        const auto& frame = client.latest();
        if (!client.ready() || frame.sequence == previous || frame.generation != client.generation()) {
            continue;
        }
        if (frame.actors.size() != 2 || frame.actors[0].id != 1 || frame.actors[1].id != 2) {
            throw std::runtime_error{"Wrong vehicle roster"};
        }
        if (!previous) {
            if (late && (frame.generation == 0 || frame.actors[0].position[2] >= -3 ||
                         frame.actors[1].position[2] >= -3)) {
                throw std::runtime_error{"Late join started at the spawn state"};
            }
            std::cout << "role=" << role << " ready=1 tick=" << frame.tick << std::endl;
        }
        previous = frame.sequence;
        for (unsigned i = 0; i < 2; ++i) {
            lanes[i].observe(frame.actors[i], client.destroyed(lanes[i].gate), frame.tick, late);
        }
        if (seat) {
            const auto& actor = frame.actors[seat - 1];
            auto& lane = lanes[seat - 1];
            const auto local = client.sample().at(seat - 1);
            if (!validActor(local)) {
                throw std::runtime_error{"Invalid local prediction"};
            }
            predicted |= local.position[2] < actor.position[2] - 0.001f;
            braking |= lane.passed;
            input.throttle = braking ? 0 : (seat == 1 ? 1.0f : 0.5f);
            input.brake = braking ? 1 : 0;
            input.turret = lane.rotated ? 0 : (seat == 1 ? 0.5f : -0.5f);
            if (!requested && lane.contactTick && frame.tick - lane.contactTick >= 45) {
                input.interact = requested = true;
            }
        }
        if (!lanes[0].passed || !lanes[1].passed ||
            std::ranges::any_of(frame.actors, [](const Actor& a) {
                return std::hypot(a.velocity[0], a.velocity[1], a.velocity[2]) > 0.08f;
            })) {
            stopped = 0;
            continue;
        }
        if (!stopped) {
            stopped = frame.tick;
        }
        if (frame.tick - stopped < 30) {
            continue;
        }
        if (seat && (!frame.processed || !requested || !predicted || client.correctionP95() > 0.5f)) {
            throw std::runtime_error{"Failed prediction, input or correction budget: " + client.diagnostics()};
        }
        for (const auto& lane : lanes) {
            if (!lane.rotated || !lane.suspended || (!late && !lane.moving)) {
                throw std::runtime_error{"Missing suspension, rotation or locomotion"};
            }
        }
        std::cout << "tracked_start_pitch_deg=" << lanes[0].peakPitch
                  << " wheeled_start_pitch_deg=" << lanes[1].peakPitch << std::endl;
        if (lanes[0].peakPitch > 3.0f) {
            throw std::runtime_error{"Tracked chassis lifted at launch"};
        }
        const auto stats = client.diagnostics();
        if (!client.leave()) {
            throw std::runtime_error{"Seat release failed"};
        }
        std::cout << "role=" << role << " tracked_z=" << frame.actors[0].position[2]
                  << " wheeled_z=" << frame.actors[1].position[2] << " " << stats << " result=passed\n";
        return;
    }
    throw std::runtime_error{"Fleet did not clear both gates: " + client.diagnostics()};
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if ((argc != 4 && argc != 5) || (argc == 5 && asciiArgument(argv[4]) != "impaired")) {
        throw std::invalid_argument{"Usage: fleet-client <package> <endpoint> <role> [impaired]"};
    }
    run(argv[1], asciiArgument(argv[2]).c_str(), asciiArgument(argv[3]), argc == 5);
    return EXIT_SUCCESS;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
}
