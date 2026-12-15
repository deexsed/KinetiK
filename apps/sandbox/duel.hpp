#pragma once

#include "match_title.hpp"
#include <kinetik/network/client.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <print>
#include <stdexcept>

namespace kinetik::sandbox {

// Local showcase. Only submit ordinary driver inputs, leaving every outcome to the server.
class DuelDriver {
public:
    physics::VehicleControl drive(const network::Snapshot& frame, network::NetworkId seat)
    {
        using namespace std::chrono_literals;
        if (!frame.match || frame.actors.size() != 2 || frame.actors[seat - 1].id != seat) {
            throw std::runtime_error{"Duel requires the two-player TDM arena"};
        }
        const auto& actor = frame.actors[seat - 1];
        if (!actor.vehicle || !actor.participant) {
            throw std::runtime_error{"Missing duel vehicle"};
        }
        if (frame.match->phase != network::MatchPhase::playing || !actor.participant->health) {
            return {};
        }
        constexpr auto duration = std::chrono::duration_cast<core::SimulationTicks>(30s);
        const auto time = std::chrono::duration<float>(duration - core::SimulationTicks{frame.match->remainingTicks}).count();
        const bool first = seat == 1;
        const float z = actor.position[2] * (first ? 1.f : -1.f);
        const float yaw = actor.vehicle->turretYaw;
        if (!moved_ && z < 6.5f && std::abs(actor.velocity[2]) > 0.5f) {
            moved_ = true;
            std::println("duel_moved=1 z={}", z);
        }
        if (!turned_ && std::abs(yaw) > 0.7f) {
            turned_ = true;
            std::println("duel_turned=1 yaw={}", yaw);
        }
        const bool advance = time > 1.f && z > 4.f;
        const float desired = time > 2.f && time < 5.f ? (first ? -0.9f : 0.9f) : 0.f;
        // Alternate after each respawn. One early attempt shows a miss, then the gate breaks.
        const bool active = first ? time < 12.f || (time >= 20.f && time < 25.f) : time >= 14.f && time < 19.f;
        const bool pulse = active && time >= next_ && (time < 5.f || std::abs(yaw) < 0.03f);
        if (pulse) next_ = time + 2.f;
        return {.throttle = advance ? 0.5f : 0.f, .brake = advance ? 0.f : 1.f,
                .turret = std::clamp(2.f * (desired - yaw), -1.f, 1.f), .interact = pulse};
    }

private:
    float next_ = 4.f;
    bool moved_{};
    bool turned_{};
};

} // namespace kinetik::sandbox
