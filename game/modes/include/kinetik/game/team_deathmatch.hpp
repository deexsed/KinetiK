#pragma once

#include <kinetik/core/time.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>

namespace kinetik::game {

struct MatchConfig {
    core::SimulationTicks duration;
    std::uint16_t scoreLimit;
    core::SimulationTicks respawnDelay;

    // Decimal duration seconds, score limit and respawn seconds separated by commas.
    // Invalid or out-of-range arguments throw std::invalid_argument.
    [[nodiscard]] static MatchConfig parse(std::string_view argument);
    void validate() const;
};

enum class Phase { waiting, playing, finished };
using SeatId = std::uint32_t;

struct Player {
    std::uint8_t team{};
    std::uint8_t health{100};
    core::SimulationTicks respawnIn{};
    std::uint16_t life{}; // Number of successful respawns in this match.
    std::uint16_t kills{};
    std::uint32_t damageDealt{}; // Actual HP removed from opposing players.
};

// Single authoritative simulation thread. The roster is copied in canonical seat
// order and stays fixed across reconnects. The server starts after all seats are ready.
class TeamDeathmatch final {
public:
    TeamDeathmatch(MatchConfig config, std::span<const SeatId> seats);

    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    [[nodiscard]] const MatchConfig& config() const noexcept { return config_; }
    [[nodiscard]] core::SimulationTicks remaining() const noexcept { return remaining_; }
    [[nodiscard]] std::uint16_t scoreLimit() const noexcept { return config_.scoreLimit; }
    [[nodiscard]] const auto& scores() const noexcept { return scores_; }
    [[nodiscard]] const auto& players() const noexcept { return players_; }
    [[nodiscard]] bool active(SeatId id) const noexcept;
    void start() noexcept;

    // Only server-confirmed events are accepted. Dead players cannot act or score.
    [[nodiscard]] bool damage(SeatId source, SeatId target, unsigned amount) noexcept;

    // Once per completed simulation step. A blocked spawn retries next tick.
    // The callback must not modify the match. It returns true after physics reset.
    void advance(auto&& respawn)
    {
        if (phase_ != Phase::playing) return;
        if (--remaining_ == core::SimulationTicks::zero()) {
            phase_ = Phase::finished;
            return;
        }
        for (auto& [id, player] : players_) {
            if (player.health) continue;
            if (player.respawnIn > core::simulationStep) {
                --player.respawnIn;
            } else if (respawn(id)) {
                player.health = Player{}.health;
                player.respawnIn = {};
                // The maximum match duration and minimum respawn delay bound this count.
                ++player.life;
            }
        }
    }

private:
    MatchConfig config_;
    Phase phase_{Phase::waiting};
    core::SimulationTicks remaining_;
    std::array<std::uint16_t, 2> scores_{};
    std::map<SeatId, Player> players_;
};

} // namespace kinetik::game
