#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/network/protocol.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace kinetik::sandbox {

struct MatchView {
    network::MatchPhase phase{};
    std::array<std::uint16_t, 2> scores{};
    std::uint16_t scoreLimit{};
    unsigned seconds{};
    std::optional<std::uint8_t> team;
    unsigned health{};
    unsigned respawnSeconds{};
    network::ContactFeedback feedback{};
    bool waitingForSpawn{};
    bool shielded{};
    bool equipped{};

    bool operator==(const MatchView&) const = default;
};

// One projection per connection. Feed accepted snapshots in increasing tick order.
class MatchDisplay {
public:
    [[nodiscard]] std::optional<MatchView> update(const network::Snapshot& snapshot, network::NetworkId seat);

private:
    struct Countdown {
        network::NetworkId seat;
        std::uint16_t life;
        std::uint64_t tick;
        std::uint32_t ticksLeft;
    };
    std::optional<Countdown> countdown_;
};

inline std::optional<MatchView> MatchDisplay::update(const network::Snapshot& snapshot, network::NetworkId seat)
{
    const auto prior = countdown_;
    countdown_.reset();
    if (!snapshot.match) {
        return std::nullopt;
    }
    const auto& match = *snapshot.match;
    const auto seconds = [](std::uint32_t ticks) {
        return static_cast<unsigned>(std::chrono::ceil<std::chrono::seconds>(core::SimulationTicks{ticks}).count());
    };
    MatchView view{match.phase, match.scores, match.scoreLimit, seconds(match.remainingTicks), std::nullopt};
    if (seat) {
        const auto actor = std::ranges::find(snapshot.actors, seat, &network::Actor::id);
        if (actor != snapshot.actors.end() && actor->participant) {
            const auto& local = *actor->participant;
            view.team = local.team;
            view.health = local.health;
            if (match.phase == network::MatchPhase::playing) {
                if (local.health) {
                    view.feedback = match.feedback;
                    view.shielded = match.shielded;
                    view.equipped = match.equipped;
                } else {
                    // A single tick can be the last countdown tick or a failed spawn.
                    // Only a later snapshot of the same life can distinguish them.
                    view.waitingForSpawn = local.respawnTicks == 1 && prior && prior->seat == seat &&
                        prior->life == local.life && snapshot.tick > prior->tick &&
                        snapshot.tick - prior->tick >= prior->ticksLeft;
                    if (!view.waitingForSpawn) view.respawnSeconds = seconds(local.respawnTicks);
                    countdown_ = Countdown{seat, local.life, snapshot.tick, local.respawnTicks};
                }
            }
        }
    }
    return view;
}

[[nodiscard]] inline std::string_view effectLabel(const MatchView& view, bool compact = false)
{
    if (view.shielded && view.equipped) return compact ? "S G" : "SHIELD / GEAR";
    if (view.shielded) return compact ? "S" : "SHIELD";
    if (view.equipped) return compact ? "G" : "GEAR";
    return {};
}

[[nodiscard]] inline std::string_view contactLabel(network::ContactFeedback feedback)
{
    using enum network::ContactFeedback;
    switch (feedback) {
    case hit: return "HIT";
    case miss: return "MISS";
    case segment: return "SEGMENT";
    case none: return {};
    }
    return {};
}

[[nodiscard]] inline std::string_view finishReason(const MatchView& view, bool compact = false)
{
    return std::ranges::max(view.scores) == view.scoreLimit ? (compact ? "SCORE" : "SCORE LIMIT") : "TIME UP";
}

[[nodiscard]] inline std::string matchResult(const MatchView& view, bool compact = false)
{
    if (view.phase != network::MatchPhase::finished) {
        return {};
    }
    if (view.scores[0] == view.scores[1]) {
        return "DRAW";
    }
    const auto winner = view.scores[0] > view.scores[1] ? 0u : 1u;
    if (view.team) {
        return *view.team == winner ? "VICTORY" : "DEFEAT";
    }
    return compact ? std::format("T{} WINS", winner + 1) : std::format("TEAM {} WINS", winner + 1);
}

[[nodiscard]] inline std::string matchTitle(const MatchView& view)
{
    auto title = std::format("KinetiK - TDM | Team 1 {} - {} Team 2 (limit {}) | {}:{:02}",
                             view.scores[0], view.scores[1], view.scoreLimit, view.seconds / 60, view.seconds % 60);
    if (view.phase == network::MatchPhase::waiting) {
        title += " | Waiting for players";
    } else if (auto result = matchResult(view); !result.empty()) {
        title += " | ";
        title += result;
    }
    if (view.team) {
        title += std::format(" | You: Team {} | HP {}", static_cast<unsigned>(*view.team) + 1, view.health);
        if (view.waitingForSpawn) {
            title += " | Waiting for spawn";
        } else if (view.respawnSeconds > 0) {
            title += std::format(" | Respawn in {}s", view.respawnSeconds);
        }
    }
    if (const auto effects = effectLabel(view); !effects.empty()) {
        title += " | ";
        title += effects;
    }
    if (const auto cue = contactLabel(view.feedback); !cue.empty()) {
        title += " | ";
        title += cue;
    }
    return title;
}

} // namespace kinetik::sandbox
