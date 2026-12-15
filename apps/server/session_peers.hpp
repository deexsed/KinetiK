#pragma once

#include "session_controls.hpp"

#include <kinetik/network/transport.hpp>

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <span>

namespace kinetik::server {

struct Peer {
    network::NetworkId seat;
    bool ready{};
    std::chrono::microseconds windowStart{};
    unsigned messages{};
    DriverInput driver;
    std::optional<core::MonotonicClock::time_point> reliableSince;

    // Multiple windows of input can be drained by a single transport pump.
    [[nodiscard]] bool admitInput(std::chrono::microseconds receivedAt) noexcept
    {
        if (!messages || receivedAt - windowStart >= std::chrono::milliseconds{100}) {
            windowStart = receivedAt;
            messages = 0;
        }
        if (messages >= 32) return false;
        ++messages;
        return true;
    }
};

using Peers = std::map<network::Connection, Peer>;

// Borrow only until the next change to the roster.
inline DriverInput* driverFor(Peers& peers, network::NetworkId seat)
{
    const auto owner = std::ranges::find_if(peers, [seat](const auto& entry) {
        return entry.second.ready && entry.second.seat == seat;
    });
    return owner == peers.end() ? nullptr : &owner->second.driver;
}

inline void broadcastDestruction(Peers& peers, network::Transport& transport, std::span<const std::byte> payload)
{
    // Catch-up steps can run before the next transport pump. Drop the
    // driver's pending commands before another step can consume them.
    std::erase_if(peers, [&](const auto& entry) {
        const auto id = entry.first;
        if (transport.send(id, payload, true)) return false;
        transport.close(id, "reliable queue full");
        return true;
    });
}

} // namespace kinetik::server
