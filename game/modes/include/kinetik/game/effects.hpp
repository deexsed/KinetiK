#pragma once

#include <kinetik/core/time.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace kinetik::game {

enum class EffectOp { add, multiply, overrideValue };
enum class Stacking { refresh, stack };
enum class Removal { onDeath, manual };
inline constexpr std::uint32_t respawnShieldSource = 1;

// Effects on incoming damage are ordered by (priority, source), lowest first.
// Refresh replaces that source. Stack adds an identical, individually timed copy.
struct Effect {
    std::uint32_t source{}; // External sources start at 2.
    EffectOp operation{};
    int value{}; // Signed HP delta, percentage or replacement HP.
    std::uint8_t priority{};
    core::SimulationTicks duration{}; // Zero has no time limit.
    Stacking stacking{};
    Removal removal{}; // Manual effects survive death but still expire.

    // Throws std::invalid_argument for an invalid external effect.
    void validate() const;
    bool operator==(const Effect&) const = default;
};

namespace detail {

// Owned and advanced by the match thread. Reserve a slot for the mode's shield
// so a full set of equipment cannot suppress it on respawn.
class DamageEffects final {
public:
    [[nodiscard]] bool apply(const Effect& effect) noexcept;
    [[nodiscard]] bool remove(std::uint32_t source) noexcept;
    void onDeath() noexcept;
    void advance() noexcept;
    [[nodiscard]] std::optional<core::SimulationTicks> remaining(std::uint32_t source) const noexcept;
    [[nodiscard]] unsigned evaluate(unsigned damage) const noexcept;

private:
    struct Entry {
        Effect effect;
        core::SimulationTicks remaining;
    };
    bool discard(auto&& expired) noexcept
    {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < size_; ++i) {
            if (expired(entries_[i])) continue;
            if (i != kept) entries_[kept] = entries_[i];
            ++kept;
        }
        const bool changed = kept != size_;
        size_ = kept;
        return changed;
    }
    static constexpr std::size_t equipmentLimit = 8;
    std::array<Entry, equipmentLimit + 1> entries_{};
    std::size_t size_{};
};

} // namespace detail
} // namespace kinetik::game
