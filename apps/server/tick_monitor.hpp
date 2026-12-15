#pragma once

#include <kinetik/core/time.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <ostream>

namespace kinetik::server {

// Non-overlapping one-second simulation windows. No growing sample storage.
// Nanoseconds use the same monotonic clock as the server scheduler.
class TickMonitor {
public:
    using Duration = core::MonotonicClock::duration;
    static constexpr auto interval = std::chrono::duration_cast<Duration>(core::simulationStep);

    void sample(std::ostream& out, Duration work, Duration physics)
    {
        samples_[size_++] = work;
        overBudget_ += work > interval;
        physicsTotal_ += physics;
        if (size_ == samples_.size()) flush(out);
    }

    void flush(std::ostream& out)
    {
        if (!size_) return;
        std::sort(samples_.begin(), samples_.begin() + size_);
        const auto percentile = [&](std::size_t p) {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(samples_[(size_ * p + 99) / 100 - 1]).count();
        };
        out << "tick_count=" << size_ << " tick_p95_ns=" << percentile(95) << " tick_p99_ns=" << percentile(99)
            << " tick_over_budget=" << overBudget_ << " physics_ns="
            << std::chrono::duration_cast<std::chrono::nanoseconds>(physicsTotal_).count() << '\n';
        size_ = overBudget_ = 0;
        physicsTotal_ = {};
    }

private:
    std::array<Duration, core::SimulationTicks::period::den> samples_{};
    std::size_t size_{}, overBudget_{};
    Duration physicsTotal_{};
};
} // namespace kinetik::server
