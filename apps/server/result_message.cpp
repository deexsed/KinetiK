#include "result_message.hpp"

#include <result_contract.hpp>

#include <stdexcept>

namespace kinetik::server {

std::string resultMessage(const MatchResult& result)
{
    result.config.validate();
    if (result.remaining > result.config.duration) {
        throw std::invalid_argument{"Invalid match result remaining time"};
    }

    namespace wire = kinetik::results::v1;
    wire::MatchResult message;
    message.set_schema_version(1);
    message.set_mode(wire::MODE_TEAM_DEATHMATCH);
    message.set_match_id(reinterpret_cast<const char*>(result.matchId.data()), result.matchId.size());
    message.set_map_id(reinterpret_cast<const char*>(result.mapId.data()), result.mapId.size());
    message.set_revision(reinterpret_cast<const char*>(result.revision.data()), result.revision.size());
    message.set_finish_tick(result.finishTick);
    message.set_remaining_ticks(static_cast<std::uint32_t>(result.remaining.count()));
    auto& config = *message.mutable_config();
    config.set_duration_ticks(static_cast<std::uint32_t>(result.config.duration.count()));
    config.set_score_limit(result.config.scoreLimit);
    config.set_respawn_delay_ticks(static_cast<std::uint32_t>(result.config.respawnDelay.count()));

    const auto [first, second] = result.scores;
    message.add_scores(first);
    message.add_scores(second);
    if (first != second) {
        message.set_winner(first > second ? 0u : 1u);
    }
    message.set_end_reason(first == result.config.scoreLimit || second == result.config.scoreLimit
                               ? wire::END_REASON_SCORE_LIMIT : wire::END_REASON_TIME_LIMIT);
    for (const auto& [seat, player] : result.players) {
        if (player.respawnIn > result.config.respawnDelay) {
            throw std::invalid_argument{"Invalid match result respawn time"};
        }
        auto& participant = *message.add_participants();
        participant.set_seat(seat);
        participant.set_team(player.team);
        participant.set_health(player.health);
        participant.set_life(player.life);
        participant.set_respawn_ticks(static_cast<std::uint32_t>(player.respawnIn.count()));
        participant.set_kills(player.kills);
        participant.set_deaths(player.life + (player.health == 0 ? 1u : 0u));
        participant.set_damage_dealt(player.damageDealt);
    }

    std::string encoded;
    if (!message.SerializeToString(&encoded)) {
        throw std::runtime_error{"Could not serialize the match result payload"};
    }
    static_cast<void>(results::parseResult(encoded));
    return encoded;
}

} // namespace kinetik::server
