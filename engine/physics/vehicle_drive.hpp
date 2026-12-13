#pragma once

#include <kinetik/physics/vehicle.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace kinetik::physics::detail {

// The single-threaded owner keeps the dynamic box and physics system alive
// longer than this registration. All distances are in chassis-local metres.
class VehicleDrive final {
public:
    VehicleDrive(JPH::PhysicsSystem& system, JPH::BodyID chassis, const VehicleTuning& tuning);
    ~VehicleDrive();
    VehicleDrive(const VehicleDrive&) = delete;
    VehicleDrive& operator=(const VehicleDrive&) = delete;

    [[nodiscard]] bool control(VehicleControl input) noexcept;
    [[nodiscard]] bool sideContact(float outwardX) noexcept;
    void respawn(JPH::RVec3Arg position, JPH::QuatArg rotation);
    void beforeStep();
    void afterStep();
    [[nodiscard]] const VehicleState& state() const noexcept { return state_; }

private:
    [[nodiscard]] JPH::Ref<JPH::VehicleConstraint> createConstraint(JPH::Body& body);
    void assistYaw(float target, float acceleration);

    JPH::PhysicsSystem& system_;
    JPH::BodyID chassis_;
    VehicleTuning tuning_;
    JPH::Ref<JPH::VehicleConstraint> vehicle_;
    VehicleControl input_{};
    VehicleState state_{};
    float trackDelta_{}; // half the difference in tread speeds, m/s
    bool pivoting_{};
    bool wallLeft_{}, wallRight_{}, releasingSide_{};
};

} // namespace kinetik::physics::detail
