#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/world/world.hpp>

#include <memory>
#include <span>

namespace kinetik::physics {

class JoltRuntime;

enum class ContactPhase { begin, persist, end };

struct ContactEvent {
    core::Uuid first;
    core::Uuid second;
    ContactPhase phase;
};

struct BodyState {
    core::Uuid id;
    world::MotionType motion;
    std::array<float, 3> velocityMps{};
    bool active = false;
};

// Single-threaded simulation. The runtime must outlive this instance. The source
// is borrowed only during construction. Invalid geometry throws std::runtime_error.
// Read-only views remain valid until the next step or destruction.
class SimulationWorld final {
public:
    SimulationWorld(const JoltRuntime& runtime, const world::World& source);
    ~SimulationWorld();
    SimulationWorld(const SimulationWorld&) = delete;
    SimulationWorld& operator=(const SimulationWorld&) = delete;

    [[nodiscard]] const world::World& world() const noexcept;
    [[nodiscard]] core::SimulationTicks elapsed() const noexcept;
    [[nodiscard]] std::span<const BodyState> bodies() const noexcept;
    [[nodiscard]] std::span<const ContactEvent> contacts() const noexcept;

    // Set a persistent world-space velocity in m/s. Rejects non-kinematic bodies,
    // missing UUIDs and invalid velocities without changing the simulation.
    [[nodiscard]] bool setKinematicVelocity(const core::Uuid& id, std::array<float, 3> velocityMps);

    // Advance exactly one fixed tick. Discard this world on a runtime error.
    void step();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kinetik::physics
