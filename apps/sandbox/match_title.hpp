#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/network/protocol.hpp>

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <string>

namespace kinetik::sandbox {

// Project one accepted server snapshot into a title. A featured participant is
// identified by its confirmed seat, not by the actor currently in camera focus.
[[nodiscard]] inline std::optional<std::string> matchTitle(const network::Snapshot& snapshot, network::NetworkId seat)
{
    if (!snapshot.match) {
        return std::nullopt;
    }
    const auto& match = *snapshot.match;
    const auto seconds = std::chrono::ceil<std::chrono::seconds>(core::SimulationTicks{match.remainingTicks}).count();
    auto title = std::format("KinetiK - TDM | Team 1 {} - {} Team 2 (limit {}) | {}:{:02}",
                             match.scores[0], match.scores[1], match.scoreLimit, seconds / 60, seconds % 60);
    switch (match.phase) {
    case network::MatchPhase::waiting:
        title += " | Waiting for players";
        break;
    case network::MatchPhase::playing:
        break;
    case network::MatchPhase::finished:
        title += match.scores[0] == match.scores[1] ? " | Draw"
            : match.scores[0] > match.scores[1] ? " | Team 1 wins" : " | Team 2 wins";
        break;
    }
    if (seat) {
        const auto actor = std::ranges::find(snapshot.actors, seat, &network::Actor::id);
        if (actor != snapshot.actors.end() && actor->participant) {
            const auto& local = *actor->participant;
            title += std::format(" | You: Team {} | HP {}", static_cast<unsigned>(local.team) + 1, local.health);
            if (match.phase == network::MatchPhase::playing && local.respawnTicks > 0) {
                const auto delay = std::chrono::ceil<std::chrono::seconds>(core::SimulationTicks{local.respawnTicks});
                title += std::format(" | Respawn in {}s", delay.count());
            }
        }
    }
    return title;
}

} // namespace kinetik::sandbox
