#include <kinetik/game/team_deathmatch.hpp>

#include <charconv>
#include <stdexcept>

namespace kinetik::game {
namespace {
using namespace std::chrono_literals;

void validate(MatchConfig config)
{
    if (config.duration < 1s || config.duration > 1h || !config.scoreLimit || config.scoreLimit > 1000 ||
        config.respawnDelay < 1s || config.respawnDelay > 10min) {
        throw std::invalid_argument{"TDM requires duration 1..3600 s, score limit 1..1000 and respawn 1..600 s"};
    }
}
} // namespace

MatchConfig MatchConfig::parse(std::string_view argument)
{
    std::array<unsigned, 3> values{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto end = argument.find(',');
        const auto token = argument.substr(0, end);
        if (token.empty() || (end == argument.npos) != (i == values.size() - 1)) {
            throw std::invalid_argument{"Expected --tdm durationSeconds,scoreLimit,respawnSeconds"};
        }
        const auto* last = token.data() + token.size();
        const auto [ptr, error] = std::from_chars(token.data(), last, values[i]);
        if (error != std::errc{} || ptr != last || values[i] > 3600) {
            throw std::invalid_argument{"Invalid TDM configuration value"};
        }
        if (end != argument.npos) argument.remove_prefix(end + 1);
    }
    const MatchConfig config{std::chrono::seconds{values[0]}, static_cast<std::uint16_t>(values[1]),
                             std::chrono::seconds{values[2]}};
    validate(config);
    return config;
}

TeamDeathmatch::TeamDeathmatch(MatchConfig config, std::span<const SeatId> seats)
    : config_{config}, remaining_{config.duration}
{
    validate(config);
    if (seats.size() < 2 || seats.size() > 16) throw std::invalid_argument{"TDM requires 2..16 vehicles"};
    SeatId previous = 0;
    for (const auto id : seats) {
        if (id <= previous) throw std::invalid_argument{"TDM seats must be positive and strictly increasing"};
        players_.emplace(id, Player{static_cast<std::uint8_t>(players_.size() % 2)});
        previous = id;
    }
}

void TeamDeathmatch::start() noexcept
{
    if (phase_ == Phase::waiting) phase_ = Phase::playing;
}

bool TeamDeathmatch::active(SeatId id) const noexcept
{
    const auto it = players_.find(id);
    return phase_ == Phase::playing && it != players_.end() && it->second.health;
}

bool TeamDeathmatch::damage(SeatId source, SeatId target, unsigned amount) noexcept
{
    if (!amount || !active(source) || !active(target)) return false;
    const auto team = players_.at(source).team;
    auto& victim = players_.at(target);
    if (team == victim.team) return false;
    if (amount < victim.health) {
        victim.health = static_cast<std::uint8_t>(victim.health - amount);
    } else {
        victim.health = 0;
        victim.respawnIn = config_.respawnDelay;
        if (++scores_[team] == config_.scoreLimit) phase_ = Phase::finished;
    }
    return true;
}

} // namespace kinetik::game
