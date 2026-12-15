#pragma once

#include <kinetik/network/client.hpp>
#include <stdexcept>

namespace kinetik::game {

// Both load clients use the same forward/reverse thresholds in metres.
// The caller holds the brake until the eight central gates are open.
class DepotDriver final {
public:
    physics::VehicleControl drive(const network::Snapshot& frame, network::NetworkId seat)
    {
        const auto& actor = frame.actors.at(seat - 1);
        if (actor.id != seat || !actor.participant || !actor.vehicle) {
            throw std::runtime_error{"Missing depot driver"};
        }
        if (!actor.participant->health) {
            reverse_ = false;
            return {.brake = 1};
        }
        const float z = actor.position[2] * (seat % 2 ? 1.f : -1.f);
        const bool rear = seat > 16;
        if (z < (rear ? 19.f : 6.f)) reverse_ = true;
        if (z > (rear ? 24.f : 14.f)) reverse_ = false;
        physics::VehicleControl control{};
        control.throttle = reverse_ ? -0.4f : 0.4f;
        if (frame.tick >= nextAction_) {
            control.interact = true;
            nextAction_ = frame.tick + 120 + seat % 17;
        }
        return control;
    }

private:
    bool reverse_{};
    std::uint64_t nextAction_{};
};

} // namespace kinetik::game
