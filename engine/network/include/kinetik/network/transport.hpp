#pragma once

#include <kinetik/core/time.hpp>

#include <steam/steamnetworkingsockets.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace kinetik::network {

using Connection = HSteamNetConnection;
inline constexpr std::size_t maxTransportPeers = 32;
inline constexpr std::size_t maxTransportMessageBytes = 96 * 1024;
inline constexpr auto authorizationTimeout = std::chrono::seconds{5};

// Reserve a connection for every configured seat, including unoccupied seats.
[[nodiscard]] constexpr std::size_t observerCapacity(std::size_t seats) noexcept
{
    return seats < maxTransportPeers ? maxTransportPeers - seats : 0;
}

enum class CloseCode : int { generic = k_ESteamNetConnectionEnd_App_Generic, sessionLeft = 1001 };

struct PeerClose {
    Connection connection;
    int code;
};

struct Received {
    Connection connection;
    std::span<const std::byte> bytes; // Borrowed only until the pump handler returns.
    bool reliable;
    // Local transport clock at receipt, independent of the application pump.
    std::chrono::microseconds receivedAt;
};

// Payload counters exclude UDP framing, encryption and retransmissions.
struct TransportDiagnostics {
    std::uint64_t sentMessages{};
    std::uint64_t sentBytes{};
    std::uint64_t receivedMessages{};
    std::uint64_t receivedBytes{};
    std::uint64_t droppedUnreliable{};
    std::uint64_t failedSends{};
    std::uint64_t rejectedConnections{};
    std::uint64_t closedByPeer{};
    std::uint64_t expiredConnections{};
    std::uint64_t invalidMessages{};
    std::optional<PeerClose> lastPeerClose;
};

struct ConnectionStats {
    int pingMs; // Negative until a round trip has been measured.
    int pendingReliableBytes;
    int pendingUnreliableBytes;
    int unackedReliableBytes;
    float outBytesPerSecond; // GNS's recent outgoing rate, including retransmissions.
};

// Standalone GNS for local direct-IP sessions, without verified endpoint identities.
// One owner per process. Construct, pump, use and destroy on the application thread.
// Initialization, binding and connection setup errors throw std::runtime_error.
class Transport final {
public:
    Transport();
    ~Transport();
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    [[nodiscard]] std::string listen(const SteamNetworkingIPAddr& endpoint);
    [[nodiscard]] Connection connect(const SteamNetworkingIPAddr& endpoint);
    [[nodiscard]] bool owns(Connection connection) const noexcept;
    [[nodiscard]] bool connected(Connection connection) const noexcept;
    // Call only after the session layer accepts the peer. Incoming connections
    // expire on pump after authorizationTimeout regardless of received traffic.
    void authorize(Connection connection) noexcept;
    void close(Connection connection, const char* reason, bool linger = false,
               CloseCode code = CloseCode::generic) noexcept;

    // Not reentrant. Handles at most 64 messages and 384 KiB of payload per call.
    // Handler exceptions propagate after releasing the current GNS message.
    void pump(const std::function<void(Received)>& handler);
    // GNS copies the payload before returning. False means not queued, including
    // optional unreliable drops. An empty or oversized payload is invalid_argument.
    [[nodiscard]] bool send(Connection connection, std::span<const std::byte> bytes, bool reliable);
    [[nodiscard]] const TransportDiagnostics& diagnostics() const noexcept { return diagnostics_; }
    [[nodiscard]] std::optional<ConnectionStats> stats(Connection connection) const noexcept;

private:
    struct Runtime {
        Runtime();
        ~Runtime();
    } runtime_;
    struct Peer {
        Connection id{};
        std::optional<core::MonotonicClock::time_point> deadline;
    };

    static void statusChanged(SteamNetConnectionStatusChangedCallback_t* event) noexcept;
    bool adopt(Connection connection, bool incoming) noexcept;

    ISteamNetworkingSockets* sockets_;
    HSteamNetPollGroup group_{};
    HSteamListenSocket listener_{};
    std::array<Peer, maxTransportPeers> peers_{};
    std::size_t admissions_{};
    TransportDiagnostics diagnostics_;
};

// Numeric IPv4:port or [IPv6]:port. Invalid endpoints throw std::invalid_argument.
[[nodiscard]] SteamNetworkingIPAddr parseEndpoint(const char* value);

} // namespace kinetik::network
