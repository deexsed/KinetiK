#pragma once

#include <kinetik/rendering/timings.hpp>
#include <algorithm>
#include <chrono>
#include <optional>

namespace kinetik::client {

// Call on the presentation thread once per completed frame during active play.
// Use the initial interval for short matches. In long matches discard the first
// minute and measure the next five minutes, including stalls at the boundary.
class FrameWindow final {
public:
    using Clock = std::chrono::steady_clock;

    void record(Clock::time_point now)
    {
        if (!start_) start_ = previous_ = now;
        if (now <= previous_) return;
        if (!warmed_ && previous_ - *start_ >= std::chrono::minutes{1}) {
            warmed_ = true;
            start_ = previous_;
            samples_ = rendering::Timings{limit};
        }
        if (previous_ - *start_ >= std::chrono::minutes{5}) return;
        samples_.add(std::chrono::duration<double, std::milli>{now - previous_}.count());
        previous_ = now;
    }

    [[nodiscard]] unsigned frames() const noexcept { return static_cast<unsigned>(samples_.size()); }
    [[nodiscard]] unsigned p95Us() const
    {
        return static_cast<unsigned>(std::clamp(samples_.p95()*1000.,0.,60000000.));
    }

private:
    static constexpr std::size_t limit = 1024 * 300;
    std::optional<Clock::time_point> start_;
    Clock::time_point previous_{};
    rendering::Timings samples_{limit};
    bool warmed_{};
};

} // namespace kinetik::client
