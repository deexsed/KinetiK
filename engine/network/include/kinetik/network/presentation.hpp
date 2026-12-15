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

// Monotonic remote playback in server ticks. Packet jitter alters the rate
// gradually. Clamp at the newest pose when the interpolation buffer runs dry.
class PlaybackClock {
public:
    [[nodiscard]] double advance(std::uint64_t latest, double elapsedTicks, double sinceReceipt);

private:
    std::optional<double> tick_;
};

// Single-threaded, one instance per connection. ID zero is a spectator.
// The caller supplies snapshots only after applying their reliable world state.
class Presentation {
public:
    explicit Presentation(NetworkId controlled, std::optional<float> maxSpeed = {});

    // Copies accepted state. Rejection leaves history, prediction and diagnostics intact.
    [[nodiscard]] bool accept(const Snapshot& snapshot);
    // Tag new commands with the active life from the last accepted snapshot.
    [[nodiscard]] std::uint16_t inputEpoch() const noexcept;
    // Predict one fixed step after the first snapshot. Interactions remain server-only.
    [[nodiscard]] bool predict(Command command);
    // Discrete HUD state at the remote playback tick, or latest for a driver.
    // Requires accepted history and a finite tick. Borrow until the next accept.
    [[nodiscard]] const Snapshot& displaySnapshot(double tick) const;
    // Remote poses clamp to the available history. Omit localFraction for the
    // exact prediction or pass [0, 1] through the current input step for display.
    [[nodiscard]] std::vector<Actor> sample(double tick, std::optional<float> localFraction = {}) const;
    [[nodiscard]] std::size_t pendingCount() const noexcept { return pending_.size(); }

    // Count corrections above 1 mm since connection. The nearest-rank p95 in
    // metres covers the most recent 1024 corrections and is zero without samples.
    [[nodiscard]] std::uint64_t correctionCount() const noexcept { return correctionCount_; }
    [[nodiscard]] float correctionP95() const;

private:
    [[nodiscard]] std::size_t playbackIndex(double tick) const;
    NetworkId controlled_;
    std::optional<float> maxSpeed_;
    std::deque<Snapshot> history_;
    std::optional<Actor> predicted_;
    std::optional<Actor> displayFrom_;
    std::optional<Actor> displayTo_;
    std::vector<Command> pending_;
    std::uint32_t predictionSuppressedThrough_{};
    std::array<float, 1024> corrections_{};
    std::uint64_t correctionCount_{};
};

} // namespace kinetik::network
