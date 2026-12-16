#pragma once

#include <kinetik/game/team_deathmatch.hpp>
#include <kinetik/network/replication.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <random>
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

inline std::minstd_rand contactOrder(const core::Uuid& matchId)
{
    const auto words = std::bit_cast<std::array<std::uint32_t, 4>>(matchId);
    std::seed_seq seed(words.begin(), words.end());
    return std::minstd_rand{seed};
}

// Contacts can change the match, including
// the eligibility of an earlier driver. Only the completed batch may drive physics.
inline void resolveControls(std::span<SeatCommand> commands, const game::TeamDeathmatch* match,
                            std::minstd_rand& order, auto&& interact)
{
    std::array<SeatCommand*, network::maxActors> contacts;
    std::size_t count{};
    for (auto& command : commands) {
        if (!command.driver) continue;
        const auto epoch = inputEpoch(match, command.id);
        command.control = command.driver->queue.consume(epoch).control;
        if (command.control.interact) contacts.at(count++) = &command;
    }
    // Preserve input and physics order. Only competing TDM actions need a tie-break.
    auto pending = std::span{contacts}.first(count);
    if (match && count > 1) std::ranges::shuffle(pending, order);
    for (auto* command : pending) {
        if (!match || match->active(command->id)) interact(command->id, *command->driver, command->control);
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
