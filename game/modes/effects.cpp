#include <kinetik/game/effects.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace kinetik::game {
namespace {

bool valid(const Effect& effect) noexcept
{
    if (!effect.source || effect.duration > std::chrono::hours{1} ||
        (effect.stacking != Stacking::refresh && effect.stacking != Stacking::stack) ||
        (effect.removal != Removal::onDeath && effect.removal != Removal::manual)) {
        return false;
    }
    switch (effect.operation) {
    case EffectOp::add: return effect.value >= -1000 && effect.value <= 1000;
    case EffectOp::multiply:
    case EffectOp::overrideValue: return effect.value >= 1 && effect.value <= 1000;
    }
    return false;
}

} // namespace

void Effect::validate() const
{
    if (source == respawnShieldSource || !valid(*this)) {
        throw std::invalid_argument{"Invalid incoming damage effect or reserved source"};
    }
}

namespace detail {

bool DamageEffects::apply(const Effect& effect) noexcept
{
    if (!valid(effect)) return false;
    if (effect.stacking == Stacking::refresh) {
        (void)remove(effect.source);
    }
    std::size_t equipment = 0;
    for (std::size_t i = 0; i < size_; ++i) {
        const auto& other = entries_[i].effect;
        if (other.source == effect.source && other != effect) return false;
        if (other.source != respawnShieldSource) ++equipment;
    }
    if (size_ >= entries_.size() || (effect.source != respawnShieldSource && equipment >= equipmentLimit)) {
        return false;
    }
    const auto end = entries_.begin() + size_;
    const auto position = std::upper_bound(entries_.begin(), end, effect, [](const Effect& value, const Entry& entry) {
        return std::tie(value.priority, value.source) < std::tie(entry.effect.priority, entry.effect.source);
    });
    std::move_backward(position, end, end + 1);
    *position = {effect, effect.duration};
    ++size_;
    return true;
}

bool DamageEffects::remove(std::uint32_t source) noexcept
{
    return discard([=](const Entry& entry) { return entry.effect.source == source; });
}

void DamageEffects::onDeath() noexcept
{
    discard([](const Entry& entry) { return entry.effect.removal == Removal::onDeath; });
}

void DamageEffects::advance() noexcept
{
    discard([](Entry& entry) {
        return entry.remaining.count() && --entry.remaining == core::SimulationTicks::zero();
    });
}

std::optional<core::SimulationTicks> DamageEffects::remaining(std::uint32_t source) const noexcept
{
    // Stacks are inserted in time order. Return the last expiry for this source.
    for (auto i = size_; i > 0; --i) {
        const auto& entry = entries_[i - 1];
        if (entry.effect.source == source) return entry.remaining;
    }
    return std::nullopt;
}

unsigned DamageEffects::evaluate(unsigned damage) const noexcept
{
    if (!damage) return 0;
    std::int64_t value = damage;
    for (std::size_t i = 0; i < size_; ++i) {
        const auto& effect = entries_[i].effect;
        switch (effect.operation) {
        case EffectOp::add: value += effect.value; break;
        case EffectOp::multiply: value = (value * effect.value + 99) / 100; break;
        case EffectOp::overrideValue: value = effect.value; break;
        }
        // Keep every positive hit meaningful and bound the next multiplication.
        value = std::clamp<std::int64_t>(value, 1, std::numeric_limits<unsigned>::max());
    }
    return static_cast<unsigned>(value);
}

} // namespace detail
} // namespace kinetik::game
