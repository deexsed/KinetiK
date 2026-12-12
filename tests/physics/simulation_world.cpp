#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace kinetik::physics;
using namespace kinetik::world;
using kinetik::core::Uuid;
using kinetik::core::simulationStep;
using kinetik::core::simulationStepSeconds;

constexpr Uuid floorId{std::byte{1}};
constexpr Uuid boxId{std::byte{2}};
constexpr Uuid platformId{std::byte{3}};
constexpr BoxHalfExtents cube{0.5f, 0.5f, 0.5f};

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

EntityHandle addBox(World& source, const Uuid& id, const LocalTransform& pose, const BoxHalfExtents& size)
{
    const auto entity = source.create(id).value();
    source.setLocalTransform(entity, pose).value();
    source.setBoxCollider(entity, size).value();
    return entity;
}

EntityHandle prepareDrop(World& source, float restitution)
{
    addBox(source, floorId, {.position = {0, -0.5f, 0}}, {8, 0.5f, 8});
    const auto box = addBox(source, boxId, {.position = {0, 4, 0}, .scale = {1, 2, 1}}, cube);
    source.setRigidBody(box, RigidBody{MotionType::dynamic, 2, 0.5f, restitution}).value();
    return box;
}

const BodyState& state(const SimulationWorld& simulation, const Uuid& id)
{
    const auto bodies = simulation.bodies();
    const auto found = std::ranges::find(bodies, id, &BodyState::id);
    require(found != bodies.end(), "Simulation did not expose body by entity UUID");
    return *found;
}

LocalTransform pose(const World& world, const Uuid& id)
{
    return world.localTransform(world.find(id).value()).value().value();
}

void fallingAndSleeping(const JoltRuntime& runtime)
{
    World editor;
    const auto box = prepareDrop(editor, 0);
    const auto original = pose(editor, boxId);
    SimulationWorld simulation{runtime, editor};
    SimulationWorld untouched{runtime, editor};
    require(!simulation.world().isAlive(box) && !untouched.world().isAlive(simulation.world().find(boxId).value()),
            "Simulation reused another world's handles");
    require(simulation.elapsed().count() == 0 && simulation.contacts().empty() && simulation.bodies().size() == 2 &&
                state(simulation, floorId).motion == MotionType::staticBody &&
                state(simulation, boxId).motion == MotionType::dynamic,
            "Incorrect initial simulation state");
    simulation.step();
    const auto first = pose(simulation.world(), boxId);
    require(simulation.elapsed() == simulationStep && simulation.contacts().empty() &&
                std::abs(state(simulation, boxId).velocityMps[1] + 9.81f * simulationStepSeconds) < 0.001f &&
                std::abs(first.position[1] - (4 - 9.81f * simulationStepSeconds * simulationStepSeconds)) < 0.0001f,
            "First tick did not integrate gravity exactly once");
    bool began = false;
    bool persisted = false;
    bool touching = false;
    for (int tick = 1; tick < 360; ++tick) {
        simulation.step();
        require(simulation.contacts().size() <= 1, "Duplicate box contact in a single tick");
        for (const auto& event : simulation.contacts()) {
            require((event.first == boxId && event.second == floorId) ||
                        (event.second == boxId && event.first == floorId),
                    "Contact did not identify both entities");
            switch (event.phase) {
            case ContactPhase::begin:
                require(!touching, "Repeated contact begin");
                touching = began = true;
                break;
            case ContactPhase::persist:
                require(touching, "Contact persisted before begin");
                persisted = true;
                break;
            case ContactPhase::end:
                require(touching, "Contact ended before begin");
                touching = false;
                break;
            }
        }
    }
    const auto rested = pose(simulation.world(), boxId);
    require(began && persisted && !state(simulation, boxId).active && simulation.elapsed() == simulationStep * 360,
            "Box did not sustain contact and sleep");
    require(rested.scale == original.scale && std::abs(rested.position[1] - 1.0f) < 0.04f &&
                pose(simulation.world(), floorId) == pose(editor, floorId),
            "Contact ignored scaled shape, changed scale or moved the floor");
    require(pose(editor, boxId) == original && pose(untouched.world(), boxId) == original &&
                untouched.elapsed().count() == 0 && untouched.contacts().empty(),
            "One simulation mutated another world");
}

void bounceAndSeparate(const JoltRuntime& runtime)
{
    World editor;
    prepareDrop(editor, 0.9f);
    SimulationWorld simulation{runtime, editor};
    bool began = false;
    bool separated = false;
    for (int tick = 0; tick < 90; ++tick) {
        simulation.step();
        for (const auto& event : simulation.contacts()) {
            if (event.phase == ContactPhase::begin) {
                began = true;
            } else if (event.phase == ContactPhase::end) {
                require(began && !separated, "Invalid contact end during rebound");
                separated = true;
            }
        }
        if (separated && pose(simulation.world(), boxId).position[1] > 1.5f &&
            state(simulation, boxId).velocityMps[1] > 1.0f) {
            require(simulation.contacts().empty(), "Contact events leaked into later ticks");
            return;
        }
    }
    throw std::runtime_error{"Restitution failed to rebound and end floor contact"};
}

void kinematicMotion(const JoltRuntime& runtime)
{
    World editor;
    prepareDrop(editor, 0);
    const auto platform = addBox(editor, platformId, {.position = {10, 2, 0}}, cube);
    editor.setRigidBody(platform, RigidBody{MotionType::kinematic}).value();
    SimulationWorld simulation{runtime, editor};
    constexpr std::array velocity{3.0f, 0.0f, -1.0f};
    require(simulation.setKinematicVelocity(platformId, {300, 400, 0}) &&
                simulation.setKinematicVelocity(platformId, velocity),
            "Valid kinematic velocity rejected");
    require(!simulation.setKinematicVelocity(boxId, velocity) && !simulation.setKinematicVelocity(floorId, velocity) &&
                !simulation.setKinematicVelocity(Uuid{std::byte{4}}, velocity) &&
                !simulation.setKinematicVelocity(platformId, {400, 400, 0}) &&
                !simulation.setKinematicVelocity(platformId, {0, std::numeric_limits<float>::infinity(), 0}) &&
                !simulation.setKinematicVelocity(platformId, {0, 0, std::numeric_limits<float>::quiet_NaN()}),
            "Invalid velocity command accepted");
    require(simulation.elapsed().count() == 0 && pose(simulation.world(), platformId) == pose(editor, platformId),
            "Setting a velocity advanced simulation time or moved the platform");
    for (int tick = 1; tick <= 60; ++tick) {
        simulation.step();
        const auto position = pose(simulation.world(), platformId).position;
        const auto seconds = static_cast<float>(tick) * simulationStepSeconds;
        require(std::abs(position[0] - (10 + 3 * seconds)) < 0.001f && position[1] == 2 &&
                    std::abs(position[2] + seconds) < 0.001f,
                "Kinematic velocity was lost or changed by an invalid command");
    }
    const auto stopped = pose(simulation.world(), platformId);
    require(simulation.setKinematicVelocity(platformId, {}), "Could not stop kinematic platform");
    simulation.step();
    require(pose(simulation.world(), platformId) == stopped &&
                state(simulation, platformId).velocityMps == std::array<float, 3>{},
            "Stopped platform continued moving");
}

void castQueries(const JoltRuntime& runtime)
{
    World editor;
    prepareDrop(editor, 0);
    const auto platform = addBox(editor, platformId, {.position = {0, 7, 0}}, cube);
    editor.setRigidBody(platform, RigidBody{MotionType::kinematic}).value();
    SimulationWorld simulation{runtime, editor};
    constexpr std::array start{0.0f, 10.0f, 0.0f};
    constexpr std::array down{0.0f, -12.0f, 0.0f};
    const auto check = [](const std::optional<CastHit>& hit, const Uuid& id, float distance, float surface) {
        require(hit && hit->entity == id, "Query selected the wrong body");
        require(std::abs(hit->fraction * 12 - distance) < 0.002f && std::abs(hit->point[1] - surface) < 0.002f,
                "Hit lost the travel fraction or target contact point");
        require(std::abs(hit->normal[0]) < 0.002f && std::abs(hit->normal[1] - 1) < 0.002f &&
                    std::abs(hit->normal[2]) < 0.002f, "Incorrect outward surface normal");
    };
    const auto checkColumn = [&](QueryFilter filter, const Uuid& id, float surface) {
        check(simulation.raycast(start, down, filter), id, 10 - surface, surface);
        check(simulation.castBox({start, cube}, down, filter), id, 9.5f - surface, surface);
    };
    checkColumn({}, platformId, 7.5f);
    checkColumn({.ignore = platformId}, boxId, 5);
    checkColumn({.kinematicBodies = false}, boxId, 5);
    checkColumn({.dynamicBodies = false, .kinematicBodies = false}, floorId, 0);
    constexpr QueryFilter noBodies{false, false, false};
    require(!simulation.raycast(start, down, noBodies) && !simulation.castBox({start, cube}, down, noBodies),
            "Disabled query layers still received a hit");
    require(!simulation.raycast({9, 10, 0}, down) && !simulation.castBox({{9, 10, 0}, cube}, down),
            "An empty column returned a hit");
    constexpr QueryFilter onlyBox{.staticBodies = false, .kinematicBodies = false};
    require(!simulation.raycast({0.75f, 10, 0}, down, onlyBox), "Ray hit outside the box");
    check(simulation.castBox({{0.75f, 10, 0}, cube}, down, onlyBox), boxId, 4.5f, 5);
    check(simulation.castBox({start, {1, 0.2f, 0.4f}, {0, 0, 0.70710677f, 0.70710677f}}, down, onlyBox),
          boxId, 4, 5);
    const auto inside = simulation.raycast({0, 7.25f, 0}, {0, 1, 0});
    const auto overlap = simulation.castBox({{0, 7.75f, 0}, cube}, {0, 1, 0});
    require(inside && inside->entity == platformId && inside->fraction == 0 && inside->normal[1] == 1 &&
                overlap && overlap->entity == platformId && overlap->fraction == 0 && overlap->normal[1] > 0.999f,
            "Query moving out of an initial overlap did not report it");

    const auto reject = [](const auto& query) {
        try {
            static_cast<void>(query());
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error{"Invalid cast was not rejected"};
    };
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    reject([&] { return simulation.raycast(start, {}); });
    reject([&] { return simulation.raycast({nan, 10, 0}, down); });
    reject([&] { return simulation.raycast(start, {0, 100'000, 0}); });
    reject([&] { return simulation.castBox({start, cube}, {0, nan, 0}); });
    reject([&] { return simulation.castBox({start, {0, 1, 1}}, down); });
    reject([&] { return simulation.castBox({start, {1, nan, 1}}, down); });
    reject([&] { return simulation.castBox({start, cube, {0, 0, 0, 2}}, down); });
    require(simulation.contacts().empty() && simulation.elapsed().count() == 0 &&
                pose(simulation.world(), platformId) == pose(editor, platformId), "A cast changed the simulation");
    require(simulation.setKinematicVelocity(platformId, {180, 0, 0}), "Could not move query target");
    simulation.step();
    const auto top = pose(simulation.world(), boxId).position[1] + 1;
    checkColumn({}, boxId, top);
    const auto x = pose(simulation.world(), platformId).position[0];
    check(simulation.raycast({x, 10, 0}, down), platformId, 2.5f, 7.5f);
}

void rotatedSurface(const JoltRuntime& runtime)
{
    World editor;
    constexpr std::array rotation{0.0f, 0.0f, 0.38268343f, 0.92387953f};
    addBox(editor, floorId, {.position = {5, 1, -2}, .rotation = rotation}, {1, 0.5f, 0.5f});
    const SimulationWorld simulation{runtime, editor};
    constexpr float diagonal = 0.70710677f;
    constexpr std::array origin{5 + 3 * diagonal, 1 + 3 * diagonal, -2.0f};
    constexpr std::array travel{-4 * diagonal, -4 * diagonal, 0.0f};
    const auto ray = simulation.raycast(origin, travel);
    const auto box = simulation.castBox({origin, cube, rotation}, travel);
    require(ray && box && std::abs(ray->fraction - 0.5f) < 0.001f && std::abs(box->fraction - 0.375f) < 0.001f,
            "Rotated query travelled the wrong distance");
    for (const auto& hit : {*ray, *box}) {
        require(hit.entity == floorId && std::abs(hit.normal[0] - diagonal) < 0.002f &&
                    std::abs(hit.normal[1] - diagonal) < 0.002f && std::abs(hit.normal[2]) < 0.002f &&
                    std::abs((hit.point[0] - 5 + hit.point[1] - 1) * diagonal - 1) < 0.002f,
                "Query returned a local normal or a contact outside the rotated face");
    }
}

void constraintsAndImpulses(const JoltRuntime& runtime)
{
    World source;
    prepareDrop(source, 0);
    addBox(source, platformId, {.position = {0, 7, 0}}, cube);
    SimulationWorld simulation{runtime, source};
    require(!simulation.constrainDistance(boxId, boxId) && !simulation.constrainDistance(platformId, floorId) &&
            !simulation.constrainDistance(boxId, {}) && simulation.constrainDistance(boxId, platformId) &&
            !simulation.constrainDistance(platformId, boxId), "Invalid constraint ownership");
    require(!simulation.applyImpulse(floorId, {1, 0, 0}) &&
            !simulation.applyImpulse(boxId, {0, std::numeric_limits<float>::quiet_NaN(), 0}) &&
            !simulation.applyImpulse(boxId, {1001, 0, 0}) &&
            simulation.applyImpulse(boxId, {4, 0, 0}), "Impulse validation failed");
    simulation.step();
    require(std::abs(state(simulation, boxId).velocityMps[0] - 2.0f) < 0.01f,
            "Impulse did not use authored mass");
    for (int i = 0; i < 120; ++i) {
        simulation.step();
        const auto p = pose(simulation.world(), boxId).position;
        require(std::abs(std::hypot(p[0], 7 - p[1], p[2]) - 3.0f) < 0.01f,
                "Distance constraint did not hold the suspended body");
    }
}

void slidingFriction(const JoltRuntime& runtime)
{
    const auto travel = [&](float friction) {
        World source;
        addBox(source, floorId, {.position = {0, -0.5f, 0}}, {10, 0.5f, 10});
        const auto body = addBox(source, boxId, {.position = {0, 0.25f, 0}}, {1, 0.25f, 1});
        source.setRigidBody(body, RigidBody{MotionType::dynamic, 1, friction}).value();
        SimulationWorld simulation{runtime, source};
        require(simulation.applyImpulse(boxId, {3, 0, 0}), "Sliding impulse rejected");
        for (int i = 0; i < 60; ++i) {
            simulation.step();
        }
        return pose(simulation.world(), boxId).position[0];
    };
    const auto smooth = travel(0);
    const auto rough = travel(1);
    require(smooth > 2.8f && smooth < 3.1f && rough > 0 && rough < 1.0f, "Friction did not slow sliding");
}

void fastBody(const JoltRuntime& runtime)
{
    World source;
    addBox(source, floorId, {}, {4, 0.025f, 4});
    const auto body = addBox(source, boxId, {.position = {0, 2, 0}}, {0.1f, 0.1f, 0.1f});
    source.setRigidBody(body, RigidBody{MotionType::dynamic, 1, 0.5f, 0, true}).value();
    SimulationWorld simulation{runtime, source};
    require(simulation.applyImpulse(boxId, {0, -240, 0}), "Fast impulse rejected");
    simulation.step();
    const auto y = pose(simulation.world(), boxId).position[1];
    require(y > 0 && y < 0.2f && !simulation.contacts().empty(), "CCD missed the thin floor");
}

void invalidHierarchy(const JoltRuntime& runtime)
{
    World editor;
    const auto parent = addBox(editor, platformId, {}, cube);
    editor.setRigidBody(parent, RigidBody{MotionType::dynamic}).value();
    const auto intermediate = editor.create(floorId).value();
    editor.setLocalTransform(intermediate, {}).value();
    editor.setParent(intermediate, parent).value();
    const auto child = addBox(editor, boxId, {.position = {0, 2, 0}}, cube);
    editor.setParent(child, intermediate).value();
    try {
        const SimulationWorld invalid{runtime, editor};
    } catch (const std::runtime_error&) {
        require(editor.parent(child).value() == intermediate && editor.parent(intermediate).value() == parent,
                "Failed simulation setup modified its source hierarchy");
        editor.setParent(child, std::nullopt).value();
        const SimulationWorld valid{runtime, editor};
        require(valid.bodies().size() == 2, "Corrected hierarchy did not allow simulation startup");
        return;
    }
    throw std::runtime_error{"Collider under a moving ancestor was accepted"};
}

} // namespace

int main() try
{
    const JoltRuntime runtime;
    fallingAndSleeping(runtime);
    bounceAndSeparate(runtime);
    kinematicMotion(runtime);
    castQueries(runtime);
    rotatedSurface(runtime);
    constraintsAndImpulses(runtime);
    slidingFriction(runtime);
    fastBody(runtime);
    invalidHierarchy(runtime);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
