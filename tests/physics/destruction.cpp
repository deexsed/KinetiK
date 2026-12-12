#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/serialization/destruction_state.hpp>

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace kinetik::physics;
using namespace kinetik::world;
using kinetik::core::Uuid;
constexpr Uuid barrier{std::byte{1}};
constexpr Uuid neighbour{std::byte{2}};
constexpr Uuid cargo{std::byte{3}};
constexpr Uuid mesh{std::byte{4}};

void require(bool condition, const char* error)
{
    if (!condition) {
        throw std::runtime_error{error};
    }
}

EntityHandle add(World& scene, Uuid id, std::array<float, 3> position)
{
    const auto entity = scene.create(id).value();
    scene.setLocalTransform(entity, {.position = position}).value();
    scene.setBoxCollider(entity, BoxHalfExtents{0.5f, 0.5f, 0.5f}).value();
    scene.setMeshAsset(entity, mesh).value();
    scene.setDestructibleSegment(entity, DestructibleSegment{}).value();
    return entity;
}

bool blocked(const SimulationWorld& simulation, float x)
{
    const auto hit = simulation.castBox({{x, 0, -3}, {0.4f, 0.4f, 0.4f}}, {0, 0, 6});
    return hit && hit->entity == (x == 0 ? barrier : neighbour);
}

void passage(const JoltRuntime& runtime)
{
    World source;
    add(source, neighbour, {1.5f, 0, 0});
    const auto original = add(source, barrier, {});
    source.setRigidBody(original, RigidBody{}).value();
    SimulationWorld simulation{runtime, source};
    SimulationWorld replay{runtime, source};
    require(blocked(simulation, 0) && blocked(simulation, 1.5f), "The original route was open");
    require(!simulation.queueDamage(barrier, 0) && !simulation.queueDamage(mesh, 1) &&
            simulation.queueDamage(barrier, 30) && simulation.queueDamage(barrier, 20),
            "Damage admission failed");
    require(simulation.segments().front().health == 100 && simulation.segmentChanges().empty(),
            "Pending damage leaked into the current frame");
    simulation.step();
    require(simulation.segmentChanges().size() == 1 && simulation.segmentChanges().front().tick.count() == 1 &&
            simulation.segmentChanges().front().remaining == SegmentState{barrier, 50} && blocked(simulation, 0),
            "Partial damage changed collision or was not aggregated");
    const auto first = kinetik::core::simulationStep;
    require(replay.replayStep(first, simulation.segmentChanges()) && blocked(replay, 0) &&
            !replay.replayStep(first, simulation.segmentChanges()) && replay.elapsed() == simulation.elapsed(),
            "Replay accepted stale damage or prematurely removed a barrier");
    require(simulation.queueDamage(neighbour, 10) &&
            simulation.queueDamage(barrier, std::numeric_limits<std::uint32_t>::max()) &&
            !simulation.queueDamage(barrier, 1) && blocked(simulation, 0), "Non-saturating or immediate destruction");
    simulation.world().forEach([&](const auto&, const auto&) {
        try {
            simulation.step();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error{"Step allowed during World iteration"};
    });
    require(simulation.elapsed() == first && blocked(simulation, 0) && simulation.segments()[0].health == 50,
            "Rejected nested step mutated segment state");
    simulation.step();
    const auto changes = simulation.segmentChanges();
    require(changes.size() == 2 && changes[0].remaining == SegmentState{barrier, 0} &&
            changes[1].remaining == SegmentState{neighbour, 90} && changes[0].tick.count() == 2,
            "Destruction events lost stable order or identity");
    const std::array duplicate{changes[0], changes[0]};
    const std::array reversed{changes[1], changes[0]};
    auto healing = changes[1];
    healing.remaining.health = 101;
    const std::array invalid{changes[0], healing};
    const auto second = 2 * first;
    require(!replay.replayStep(second, duplicate) && !replay.replayStep(second, reversed) &&
            !replay.replayStep(second, invalid) && blocked(replay, 0) && replay.replayStep(second, changes) &&
            !blocked(replay, 0) && blocked(replay, 1.5f) && replay.segments()[1].health == 90 &&
            replay.replayStep(3 * first, {}) && replay.segmentChanges().empty() && !replay.replayStep(3 * first, {}) &&
            replay.queueDamage(neighbour, 10) && !replay.replayStep(4 * first, {}),
            "Invalid replay mutated the baseline or replay diverged");
    const auto& scene = simulation.world();
    const auto handle = scene.find(barrier).value();
    require(!scene.meshAsset(handle).value() && !scene.boxCollider(handle).value() &&
            !scene.rigidBody(handle).value() && scene.localTransform(handle).value() &&
            !blocked(simulation, 0) && !simulation.raycast({0, 0, -3}, {0, 0, 6}) &&
            blocked(simulation, 1.5f) && simulation.bodies().size() == 1,
            "Segment removal did not open only its own passage");
    require(!simulation.queueDamage(barrier, 1), "Destroyed segment accepted damage");
    using namespace kinetik::serialization;
    const DestructionState state{Uuid{std::byte{7}}, Revision{std::byte{9}}, simulation.elapsed(),
                                 {simulation.segments().begin(), simulation.segments().end()}};
    const auto decoded = decodeDestructionState(encodeDestructionState(state));
    SimulationWorld restored{runtime, source, decoded.tick, decoded.segments};
    require(restored.elapsed() == simulation.elapsed() && restored.segmentChanges().empty() &&
            !blocked(restored, 0) && blocked(restored, 1.5f) && !restored.queueDamage(barrier, 1) &&
            restored.queueDamage(neighbour, 90), "Restored passage or remaining health differs");
    restored.step();
    require(restored.segmentChanges().size() == 1 && restored.segmentChanges()[0].tick.count() == 3 &&
            !blocked(restored, 1.5f), "Damage after restore lost the tick or health");
    const auto rejected = [&](DestructionState invalid) {
        try {
            SimulationWorld bad{runtime, source, invalid.tick, invalid.segments};
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    auto bad = decoded;
    bad.tick = {};
    require(rejected(bad), "Accepted pre-damaged initial tick");
    bad = decoded;
    bad.segments.back().health = 101;
    require(rejected(bad), "Accepted health above the authored limit");
    bad.segments.back() = bad.segments.front();
    require(rejected(bad), "Accepted mismatched fragment UUID");
    bad.segments.pop_back();
    require(rejected(bad), "Accepted missing segment");
    simulation.step();
    require(simulation.segmentChanges().empty() && source.meshAsset(original).value() == mesh &&
            source.destructibleSegment(original).value()->health == 100, "Duplicate event or editor mutation");
    const SimulationWorld restarted{runtime, source};
    require(blocked(restarted, 0) && restarted.segments().front().health == 100 &&
            restarted.world().meshAsset(restarted.world().find(barrier).value()).value() == mesh,
            "Restart failed to restore the barrier");
}

void simultaneousDamage(const JoltRuntime& runtime)
{
    World source;
    constexpr auto count = kinetik::serialization::maxCollisionBoxes;
    for (std::size_t i = 0; i < count; ++i) {
        Uuid id{std::byte{1}, static_cast<std::byte>(i >> 8), static_cast<std::byte>(i & 255)};
        add(source, id, {2.0f * static_cast<float>(i % 64), 0, 2.0f * static_cast<float>(i / 64)});
    }
    SimulationWorld simulation{runtime, source};
    for (const auto& segment : simulation.segments()) {
        require(simulation.queueDamage(segment.id, 99) && simulation.queueDamage(segment.id, 1),
                "Failed to coalesce simultaneous damage");
    }
    simulation.step();
    require(simulation.bodies().empty() && simulation.segmentChanges().size() == count,
            "Mass destruction left bodies or dropped events");
    for (std::size_t i = 0; i < count; ++i) {
        const auto& change = simulation.segmentChanges()[i];
        require(change.remaining == simulation.segments()[i] && change.remaining.health == 0,
                "Incorrect segment state after mass destruction");
    }
    simulation.step();
    require(simulation.segmentChanges().empty(), "Mass destruction events repeated");
}

void support(const JoltRuntime& runtime)
{
    World source;
    add(source, barrier, {});
    const auto body = source.create(cargo).value();
    source.setLocalTransform(body, {.position = {0, 1, 0}}).value();
    source.setBoxCollider(body, BoxHalfExtents{0.4f, 0.4f, 0.4f}).value();
    source.setRigidBody(body, RigidBody{MotionType::dynamic}).value();
    SimulationWorld simulation{runtime, source};
    for (int i = 0; i < 180; ++i) {
        simulation.step();
    }
    require(!simulation.bodies().back().active, "Cargo failed to sleep");
    require(simulation.queueDamage(barrier, 100), "Could not remove support");
    for (int i = 0; i < 30; ++i) {
        simulation.step();
    }
    require(simulation.bodies().size() == 1 && simulation.bodies().front().velocityMps[1] < -4,
            "Removing a support left a sleeping body floating");
}

} // namespace

int main() try
{
    const JoltRuntime runtime;
    passage(runtime);
    support(runtime);
    simultaneousDamage(runtime);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
