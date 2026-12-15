#include <kinetik/game/team_deathmatch.hpp>
#include <session_limits.hpp>

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace kinetik::game {

void MatchConfig::validate() const
{
    using namespace std::chrono_literals;
    if (duration < 1s || duration > 1h || !scoreLimit || scoreLimit > 1000 ||
        respawnDelay < 1s || respawnDelay > 10min) {
        throw std::invalid_argument{"TDM requires duration 1..3600 s, score limit 1..1000 and respawn 1..600 s"};
    }
}

namespace {
template<std::size_t N>
std::array<unsigned, N> parseValues(std::string_view argument, const char* usage)
{
    std::array<unsigned, N> values{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto end = argument.find(',');
        const auto token = argument.substr(0, end);
        if (token.empty() || (end == argument.npos) != (i == values.size() - 1)) {
            throw std::invalid_argument{usage};
        }
        const auto* last = token.data() + token.size();
        const auto [ptr, error] = std::from_chars(token.data(), last, values[i]);
        if (error != std::errc{} || ptr != last) {
            throw std::invalid_argument{usage};
        }
        if (end != argument.npos) argument.remove_prefix(end + 1);
    }
    return values;
}
} // namespace

MatchConfig MatchConfig::parse(std::string_view argument)
{
    const auto values = parseValues<3>(argument, "Expected --tdm durationSeconds,scoreLimit,respawnSeconds");
    if (values[1] > 1000) throw std::invalid_argument{"Invalid TDM score limit"};
    const MatchConfig config{std::chrono::seconds{values[0]}, static_cast<std::uint16_t>(values[1]),
                             std::chrono::seconds{values[2]}};
    config.validate();
    return config;
}

void RespawnShield::validate() const
{
    using namespace std::chrono_literals;
    if (duration < 1s || duration > 10min || !damagePercent || damagePercent >= 100) {
        throw std::invalid_argument{"Respawn shield requires 1..600 s and 1..99 percent incoming damage"};
    }
}

RespawnShield RespawnShield::parse(std::string_view argument)
{
    const auto values = parseValues<2>(argument, "Expected --respawn-shield durationSeconds,damagePercent");
    const RespawnShield shield{std::chrono::seconds{values[0]}, values[1]};
    shield.validate();
    return shield;
}

TeamDeathmatch::TeamDeathmatch(MatchConfig config, std::span<const SeatId> seats,
                               std::optional<RespawnShield> shield)
    : config_{config}, remaining_{config.duration}
{
    config_.validate();
    if (shield) {
        shield->validate();
        shield_ = Effect{respawnShieldSource, EffectOp::multiply, static_cast<int>(shield->damagePercent),
                         255, shield->duration, Stacking::refresh, Removal::onDeath};
    }
    if (seats.size() < 2 || seats.size() > contracts::maxSeats) throw std::invalid_argument{"Invalid TDM seat count"};
    SeatId previous = 0;
    for (const auto id : seats) {
        if (id <= previous) throw std::invalid_argument{"TDM seats must be positive and strictly increasing"};
        players_.emplace(id, Player{static_cast<std::uint8_t>(players_.size() % 2)});
        effects_.try_emplace(id);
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

bool TeamDeathmatch::applyEffect(SeatId target, const Effect& effect) noexcept
{
    const auto it = players_.find(target);
    return phase_ != Phase::finished && it != players_.end() && it->second.health &&
           effect.source != respawnShieldSource && effects_.at(target).apply(effect);
}

bool TeamDeathmatch::removeEffect(SeatId target, std::uint32_t source) noexcept
{
    const auto it = effects_.find(target);
    return phase_ != Phase::finished && it != effects_.end() && source != respawnShieldSource &&
           it->second.remove(source);
}

std::optional<core::SimulationTicks> TeamDeathmatch::effectRemaining(SeatId target, std::uint32_t source) const noexcept
{
    const auto it = effects_.find(target);
    return it == effects_.end() ? std::nullopt : it->second.remaining(source);
}

bool TeamDeathmatch::hasEffect(SeatId target, std::uint32_t source) const noexcept
{
    return effectRemaining(target, source).has_value();
}

bool TeamDeathmatch::shielded(SeatId target) const noexcept
{
    return hasEffect(target, respawnShieldSource);
}

unsigned TeamDeathmatch::incomingDamage(SeatId target, unsigned amount) const noexcept
{
    const auto it = effects_.find(target);
    return it == effects_.end() ? 0 : it->second.evaluate(amount);
}

bool TeamDeathmatch::damage(SeatId source, SeatId target, unsigned amount) noexcept
{
    if (!amount || !active(source) || !active(target)) return false;
    auto& attacker = players_.at(source);
    auto& victim = players_.at(target);
    if (attacker.team == victim.team) return false;

    const auto removed = std::min(incomingDamage(target, amount), static_cast<unsigned>(victim.health));
    victim.health = static_cast<std::uint8_t>(victim.health - removed);
    attacker.damageDealt += removed;
    if (!victim.health) {
        effects_.at(target).onDeath();
        ++attacker.kills;
        victim.respawnIn = config_.respawnDelay;
        if (++scores_[attacker.team] == config_.scoreLimit) phase_ = Phase::finished;
    }
    return true;
}

} // namespace kinetik::game
