#pragma once

#include <kinetik/serialization/collision_asset.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <span>

namespace kinetik::test {

using Vector3 = std::array<float, 3>;

enum class VehicleKind {
    tracked,
    wheeled
};

struct DriverInput {
    float throttle = 0.0f;  // Positive is forward, [-1, 1].
    float steering = 0.0f;  // Positive turns right, [-1, 1].
    float brake = 0.0f;     // [0, 1].
};

struct ChassisState {
    Vector3 position;         // m, right-handed, +Y up and -Z forward.
    std::array<float, 4> rotation; // Unit quaternion in XYZW order.
    Vector3 linearVelocity;   // m/s.
    Vector3 angularVelocity;  // rad/s.
};

struct CameraSample {
    Vector3 focus;
    Vector3 eye;
    bool clipped;
};

// Single-threaded Phase 1 harness. A process-wide JoltRuntime must outlive it.
// Construction consumes no geometry references. State is rigid-body state
// only. Reconciliation does not restore the vehicle controller's drivetrain.
class VehicleRig final {
public:
    static constexpr float stepSeconds = 1.0f / 60.0f;
    static constexpr float spawnHeight = 0.88f;
    static constexpr float chassisHalfLength = 1.50f;

    VehicleRig(VehicleKind kind, std::span<const serialization::StaticBox> geometry,
               Vector3 spawn, std::size_t barrierIndex);
    ~VehicleRig();

    VehicleRig(const VehicleRig&) = delete;
    VehicleRig& operator=(const VehicleRig&) = delete;

    void step(DriverInput input);
    [[nodiscard]] ChassisState state() const;
    void restoreState(const ChassisState& state);
    void setBarrier(bool enabled);
    [[nodiscard]] bool barrierEnabled() const;
    [[nodiscard]] bool barrierContact() const;
    [[nodiscard]] std::size_t suspensionContacts() const;
    [[nodiscard]] CameraSample camera(float orbitRadians = 0.0f) const;

private:
    struct World;
    std::unique_ptr<World> world_;
};

} // namespace kinetik::test
