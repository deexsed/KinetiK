#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/game/effects.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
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

// Optional server rule. A successful respawn starts a fresh interval.
struct RespawnShield {
    core::SimulationTicks duration;
    unsigned damagePercent; // Fraction of incoming damage retained, 1..99 percent.

    // Decimal seconds and retained percent. Invalid input throws std::invalid_argument.
    [[nodiscard]] static RespawnShield parse(std::string_view argument);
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
    TeamDeathmatch(MatchConfig config, std::span<const SeatId> seats,
                   std::optional<RespawnShield> shield = std::nullopt);

    [[nodiscard]] Phase phase() const noexcept { return phase_; }
    [[nodiscard]] const MatchConfig& config() const noexcept { return config_; }
    [[nodiscard]] core::SimulationTicks remaining() const noexcept { return remaining_; }
    [[nodiscard]] std::uint16_t scoreLimit() const noexcept { return config_.scoreLimit; }
    [[nodiscard]] const auto& scores() const noexcept { return scores_; }
    [[nodiscard]] const auto& players() const noexcept { return players_; }
    [[nodiscard]] bool active(SeatId id) const noexcept;
    void start() noexcept;

    // Invalid effects, full stacks, dead targets and finished matches reject applications atomically.
    // Setup effects applied before start use the same clock as the match.
    [[nodiscard]] bool applyEffect(SeatId target, const Effect& effect) noexcept;
    // Remove all stacks from an external source before the match ends.
    [[nodiscard]] bool removeEffect(SeatId target, std::uint32_t source) noexcept;
    // Last stack's expiry in ticks. Zero means permanent, nullopt means absent.
    [[nodiscard]] std::optional<core::SimulationTicks> effectRemaining(SeatId target, std::uint32_t source) const noexcept;
    [[nodiscard]] bool hasEffect(SeatId target, std::uint32_t source) const noexcept;
    [[nodiscard]] bool shielded(SeatId target) const noexcept;
    // Effective amount before health capping. Unknown targets return zero.
    [[nodiscard]] unsigned incomingDamage(SeatId target, unsigned amount) const noexcept;

    // Only server-confirmed events are accepted. Dead players cannot act or score.
    [[nodiscard]] bool damage(SeatId source, SeatId target, unsigned amount) noexcept;

    // Once per completed simulation step. A blocked spawn retries next tick.
    // The callback must not modify the match. It returns true after physics reset.
    void advance(auto&& respawn)
    {
        if (phase_ != Phase::playing) return;
        for (auto& [id, effects] : effects_) effects.advance();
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
                if (shield_) (void)effects_.at(id).apply(*shield_);
            }
        }
    }

private:
    MatchConfig config_;
    std::optional<Effect> shield_;
    std::map<SeatId, detail::DamageEffects> effects_;
    Phase phase_{Phase::waiting};
    core::SimulationTicks remaining_;
    std::array<std::uint16_t, 2> scores_{};
    std::map<SeatId, Player> players_;
};

} // namespace kinetik::game
