#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/physics/vehicle.hpp>
#include <kinetik/world/segment_state.hpp>
#include <kinetik/world/world.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace kinetik::physics {

class JoltRuntime;

using world::SegmentState;

// One authoritative change per affected segment per tick, sorted by UUID.
// Zero remaining health marks the unique transition to a destroyed segment.
struct SegmentChange {
    core::SimulationTicks tick;
    SegmentState remaining;
};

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

struct QueryFilter {
    bool staticBodies = true;
    bool dynamicBodies = true;
    bool kinematicBodies = true;
    std::optional<core::Uuid> ignore{};
};

struct QueryBox {
    std::array<float, 3> center{};
    world::BoxHalfExtents halfExtents{};
    std::array<float, 4> rotationXYZW{0, 0, 0, 1};
};

struct CastHit {
    core::Uuid entity;
    float fraction; // Travel along the displacement in [0, 1]. Initial overlap yields zero.
    std::array<float, 3> point; // Contact on the target in world metres, or the ray origin if inside.
    std::array<float, 3> normal; // World-space outward unit normal of the target.
};

// Single-threaded simulation. The runtime must outlive this instance. The source
// is borrowed only during construction. Invalid geometry throws std::runtime_error.
// Read-only views remain valid until the next step or destruction.
class SimulationWorld final {
public:
    SimulationWorld(const JoltRuntime& runtime, const world::World& source);
    // Restore only destruction at a tick boundary. Caller checks map identity and
    // revision. Other bodies start at authored poses. No historical events fire.
    SimulationWorld(const JoltRuntime& runtime, const world::World& source,
                    core::SimulationTicks tick, std::span<const SegmentState> snapshot);
    ~SimulationWorld();
    SimulationWorld(const SimulationWorld&) = delete;
    SimulationWorld& operator=(const SimulationWorld&) = delete;

    [[nodiscard]] const world::World& world() const noexcept;
    [[nodiscard]] core::SimulationTicks elapsed() const noexcept;
    [[nodiscard]] std::span<const BodyState> bodies() const noexcept;
    [[nodiscard]] std::span<const ContactEvent> contacts() const noexcept;
    [[nodiscard]] std::span<const SegmentState> segments() const noexcept;
    [[nodiscard]] std::span<const SegmentChange> segmentChanges() const noexcept;

    // Attach once to a dynamic root box with positive scale, before distance constraints.
    // Suspension coordinates and the centre of mass are metres in the unscaled body frame.
    // Invalid tuning, a missing chassis or a centre outside its box return false.
    [[nodiscard]] bool attachVehicle(const core::Uuid& id, const VehicleTuning& tuning);
    // Return the attached chassis to its authored pose and clear its drive state.
    // Returns false without changes if the pose is occupied, the vehicle is absent
    // or the scene is being iterated. A successful reset is visible immediately.
    [[nodiscard]] bool respawnVehicle(const core::Uuid& id);
    // The last valid input applies to the next fixed tick only. Missing input is neutral.
    // Interactions are authorized separately by gameplay. Returns false for invalid input
    // or an unattached body. The state is a copy from the last completed step.
    [[nodiscard]] bool controlVehicle(const core::Uuid& id, VehicleControl control);
    [[nodiscard]] std::optional<VehicleState> vehicleState(const core::Uuid& id) const;

    // Owner-thread input, after gameplay authorization. Damage accumulates
    // until the next tick without altering the current geometry. Rejects zero,
    // unknown segments and segments that are already exhausted.
    [[nodiscard]] bool queueDamage(const core::Uuid& id, std::uint32_t amount);

    // Advance one tick using the authoritative segment changes for that tick.
    // Requires the same map revision and baseline. Rejects unsorted, stale or
    // conflicting changes without stepping. An empty batch advances a quiet tick.
    [[nodiscard]] bool replayStep(core::SimulationTicks tick, std::span<const SegmentChange> changes);

    // Synchronous closest-hit queries on the owner thread. The box keeps its
    // orientation throughout the sweep. A miss returns nullopt. Invalid inputs
    // throw std::invalid_argument: endpoints outside ±100 km, travel under 1 µm,
    // half-extents outside [0.001, 10000] metres or a non-unit XYZW rotation.
    [[nodiscard]] std::optional<CastHit> raycast(std::array<float, 3> origin, std::array<float, 3> displacement,
                                                 QueryFilter filter = {}) const;
    [[nodiscard]] std::optional<CastHit> castBox(const QueryBox& box, std::array<float, 3> displacement,
                                                 QueryFilter filter = {}) const;

    // Set a persistent world-space velocity in m/s. Rejects non-kinematic bodies,
    // missing UUIDs and invalid velocities without changing the simulation.
    [[nodiscard]] bool setKinematicVelocity(const core::Uuid& id, std::array<float, 3> velocityMps);

    // One centre impulse in N s for a dynamic body. Rejects invalid input and
    // results above the 500 m/s speed limit. BodyState updates after step().
    [[nodiscard]] bool applyImpulse(const core::Uuid& id, std::array<float, 3> impulse);

    // Preserve the current centre distance until world destruction. At least
    // one body must be dynamic. Duplicate pairs and missing bodies return false.
    [[nodiscard]] bool constrainDistance(core::Uuid first, core::Uuid second);

    // Advance exactly one fixed tick. Discard this world on a runtime error.
    void step();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kinetik::physics
