#pragma once

#include <kinetik/network/protocol.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace kinetik::network {

inline constexpr float driveSpeedMps = 3.0F;
inline constexpr std::uint32_t inputWindow = 64;

// Single-threaded, one instance per connection. ID zero is a spectator.
// The caller supplies snapshots only after applying their reliable world state.
class Presentation {
public:
    explicit Presentation(NetworkId controlled) : controlled_{controlled} {}

    // Copies accepted state. Rejection leaves history, prediction and diagnostics intact.
    [[nodiscard]] bool accept(const Snapshot& snapshot);
    // Predict one fixed step after the first snapshot. Interactions remain server-only.
    [[nodiscard]] bool predict(Command command);
    // Fractional server tick. Remote poses clamp to the available history, while
    // the local actor always reflects the latest reconciled prediction.
    [[nodiscard]] std::vector<Actor> sample(double tick) const;
    [[nodiscard]] std::size_t pendingCount() const noexcept { return pending_.size(); }

    // Count corrections above 1 mm since connection. The nearest-rank p95 in
    // metres covers the most recent 1024 corrections and is zero without samples.
    [[nodiscard]] std::uint64_t correctionCount() const noexcept { return correctionCount_; }
    [[nodiscard]] float correctionP95() const;

private:
    NetworkId controlled_;
    std::deque<Snapshot> history_;
    std::optional<Actor> predicted_;
    std::vector<Command> pending_;
    std::array<float, 1024> corrections_{};
    std::uint64_t correctionCount_{};
};

} // namespace kinetik::network
