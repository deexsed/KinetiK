#pragma once

#include <kinetik/game/team_deathmatch.hpp>
#include <kinetik/network/replication.hpp>

#include <optional>
#include <span>

namespace kinetik::server {

struct DriverInput {
    network::InputQueue queue;
    network::ContactFeedback feedback{};
    core::SimulationTicks feedbackUntil{};
};

struct SeatCommand {
    network::NetworkId id{};
    DriverInput* driver{}; // Borrowed for one tick. Null for a vacant seat.
    physics::VehicleControl control{};
};

inline std::optional<std::uint16_t> inputEpoch(const game::TeamDeathmatch* match, network::NetworkId id)
{
    if (!match) return 0;
    if (!match->active(id)) return std::nullopt;
    return network::activeInputEpoch(match->players().at(id).life);
}

// Commands are ordered by seat ID. Contacts can change the match, including
// the eligibility of an earlier driver. Only the completed batch may drive physics.
inline void resolveControls(std::span<SeatCommand> commands, const game::TeamDeathmatch* match, auto&& interact)
{
    for (auto& command : commands) {
        if (!command.driver) continue;
        const auto epoch = inputEpoch(match, command.id);
        command.control = command.driver->queue.consume(epoch).control;
        if (command.control.interact) interact(command.id, *command.driver, command.control);
    }
    for (auto& command : commands) {
        if (!command.driver || (match && !match->active(command.id))) {
            if (command.driver) {
                command.driver->queue.neutralizePending();
                command.driver->feedback = network::ContactFeedback::none;
            }
            command.control = {.brake = 1};
        }
    }
}

} // namespace kinetik::server
