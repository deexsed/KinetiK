#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/game/team_deathmatch.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace kinetik::server {

inline constexpr std::size_t maxResultBytes = 16'384;

struct MatchResult {
    core::Uuid matchId;
    core::Uuid mapId;
    serialization::Revision revision;
    std::uint64_t finishTick;
    game::MatchConfig config;
    core::SimulationTicks remaining;
    std::array<std::uint16_t, 2> scores;
    std::map<game::SeatId, game::Player> players;
};

// Synchronous local storage codec. Invalid results and noncanonical records throw.
[[nodiscard]] std::string encodeResult(const MatchResult& result);
[[nodiscard]] MatchResult decodeResult(std::string_view text);

} // namespace kinetik::server
