#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/serialization/map_world.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {

using namespace kinetik::physics;
using namespace kinetik::serialization;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void checkPassage(const SimulationWorld& simulation, const StaticBox& segment, bool open)
{
    // Start outside the bounding sphere so an initial overlap cannot pass as a sweep hit.
    const auto& h = segment.halfExtents;
    const float distance = std::hypot(h[0], h[1], h[2]) + 0.5f;
    QueryBox probe{segment.center, {0.1f, 0.1f, 0.1f}};
    probe.center[2] -= distance;
    const auto hit = simulation.castBox(probe, {0, 0, 2 * distance});
    if (open) {
        require(!hit, "Destroyed segment still blocks the passage");
    } else {
        require(hit && hit->entity == segment.id && hit->fraction > 0 && hit->fraction < 1,
                "Sweep did not reach the expected intact segment");
    }
}

void checkChange(const SimulationWorld& simulation, kinetik::core::SimulationTicks tick, SegmentState expected)
{
    const auto changes = simulation.segmentChanges();
    require(simulation.elapsed() == tick && changes.size() == 1 && changes.front().tick == tick &&
            changes.front().remaining == expected, "Unexpected damage event, segment health or tick");
}

void checkPackage(const std::filesystem::path& directory, const std::filesystem::path& snapshot)
{
    const auto map = readMapPackage(directory / "manifest.kmap");
    const auto collision = readMapCollision(directory, map);
    const auto source = makeMapWorld(map, collision);
    std::array<SegmentState, 2> initial{};
    std::array<const StaticBox*, 2> boxes{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < map.bodies.size(); ++i) {
        const auto& body = map.bodies[i];
        if (body.segment) {
            require(count < initial.size() && body.motion == kinetik::world::MotionType::staticBody,
                    "Expected two static destructible segments");
            initial[count] = {body.entityId, body.segment->health};
            boxes[count++] = &collision.boxes[i];
        }
    }
    require(count == initial.size(), "Expected two destructible segments in the map");
    const std::size_t target = initial[0].health > 1 ? 0 : 1;
    const auto& barrier = *boxes[target];
    const auto& neighbour = *boxes[1 - target];
    const auto health = initial[target].health;
    require(health > 1, "At least one segment must allow partial damage");

    const JoltRuntime runtime;
    SimulationWorld simulation{runtime, *source};
    const auto checkInitial = [&](const SimulationWorld& world) {
        require(world.elapsed().count() == 0 && world.segmentChanges().empty() &&
                std::ranges::equal(world.segments(), initial), "Initial segment state differs from KMAP");
        checkPassage(world, barrier, false);
        checkPassage(world, neighbour, false);
    };
    checkInitial(simulation);
    const auto partial = health / 2;
    require(simulation.queueDamage(barrier.id, partial), "Partial damage rejected");
    simulation.step();
    checkChange(simulation, kinetik::core::simulationStep, {barrier.id, health - partial});
    checkPassage(simulation, barrier, false);
    require(simulation.queueDamage(barrier.id, health - partial), "Final damage rejected");
    checkPassage(simulation, barrier, false);
    simulation.step();
    checkChange(simulation, 2 * kinetik::core::simulationStep, {barrier.id, 0});
    checkPassage(simulation, barrier, true);
    checkPassage(simulation, neighbour, false);

    const auto segments = simulation.segments();
    const DestructionState state{map.mapId, map.revision, simulation.elapsed(), {segments.begin(), segments.end()}};
    const auto bytes = encodeDestructionState(state);
    if (!snapshot.empty() && !std::filesystem::exists(snapshot)) {
        std::ofstream file{snapshot, std::ios::binary | std::ios::noreplace};
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        file.close();
    }
    const auto decoded = snapshot.empty() ? decodeDestructionState(bytes, map) : readDestructionState(snapshot, map);
    auto expected = initial;
    expected[target].health = 0;
    require(decoded == state && std::ranges::equal(decoded.segments, expected), "KDST lost map or segment state");
    const SimulationWorld restored{runtime, *source, decoded.tick, decoded.segments};
    require(restored.elapsed() == state.tick && restored.segmentChanges().empty() &&
            std::ranges::equal(restored.segments(), expected), "Restoration changed state or replayed events");
    checkPassage(restored, barrier, true);
    checkPassage(restored, neighbour, false);
    checkInitial(SimulationWorld{runtime, *source});
    std::cout << "map=" << kinetik::core::uuidString(map.mapId) << " tick=" << state.tick.count()
              << " segment=" << kinetik::core::uuidString(barrier.id)
              << " passage=open neighbour=closed restored=open restart=closed result=passed\n";
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2 || argc == 3, "Usage: kinetik-package-destruction-check <package> [snapshot.kdst]");
    checkPackage(std::filesystem::path{argv[1]}, argc == 3 ? std::filesystem::path{argv[2]} : std::filesystem::path{});
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
