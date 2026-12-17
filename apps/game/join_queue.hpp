#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <stop_token>

namespace kinetik::client {

struct ActiveAssignment {};

inline void waitForRetry(std::stop_token stop, std::chrono::steady_clock::duration delay)
{
    std::mutex mutex;
    std::unique_lock lock{mutex};
    std::condition_variable_any wake;
    wake.wait_for(lock, stop, delay, [] { return false; });
}

// Only a confirmed conflict guarantees that ticket issuance was rolled back.
// Cover one unrenewed 60-second lease, retrying sooner for a normal match exit.
template<class Wait = decltype(&waitForRetry)>
auto joinQueue(std::stop_token stop, auto issue, auto onConflict, Wait wait = waitForRetry)
    -> std::optional<decltype(issue())>
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + 65s;
    for (unsigned attempt = 0; !stop.stop_requested(); ++attempt) {
        try {
            return issue();
        } catch (const ActiveAssignment&) {
            const auto now = Clock::now();
            if (attempt >= 16 || now >= deadline) break;
            if (attempt == 0) onConflict();
            const auto delay = attempt < 4 ? 1s : 5s;
            wait(stop, std::min<Clock::duration>(delay, deadline - now));
        }
    }
    return std::nullopt;
}

} // namespace kinetik::client
