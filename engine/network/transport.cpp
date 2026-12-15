#include <kinetik/network/transport.hpp>

#include <steam/isteamnetworkingutils.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace kinetik::network {
namespace {

// GNS owns process-wide state. It dispatches callbacks synchronously on RunCallbacks.
std::atomic_flag runtimeActive{};
thread_local Transport* callbackReceiver{};

struct PumpScope {
    explicit PumpScope(Transport& receiver)
    {
        if (callbackReceiver) {
            throw std::logic_error{"Recursive transport pump"};
        }
        callbackReceiver = &receiver;
    }
    ~PumpScope() { callbackReceiver = nullptr; }
    PumpScope(const PumpScope&) = delete;
    PumpScope& operator=(const PumpScope&) = delete;
};

constexpr auto invalidConnection = k_HSteamNetConnection_Invalid;
constexpr int maxMessagesPerPump = 64;
constexpr auto maxBytesPerPump = 4 * maxTransportMessageBytes;
static_assert(maxTransportMessageBytes <= k_cbMaxSteamNetworkingSocketsMessageSizeSend);

// Listener options are inherited by its incoming connections. Standalone local
// sessions have no CA and must never carry account credentials or login tickets.
const auto options = [] {
    // Keep GNS's 10 s handshake window: a reconnect can reuse a UDP endpoint
    // whose previous session is still in GNS FinWait (5 s). Admission is separate.
    std::array<SteamNetworkingConfigValue_t, 5> result{};
    result[0].SetInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 1);
    result[1].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, maxTransportMessageBytes);
    result[2].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, 4 * maxTransportMessageBytes);
    result[3].SetInt32(k_ESteamNetworkingConfig_RecvBufferMessages, 128);
    result[4].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, 4 * maxTransportMessageBytes);
    return result;
}();

} // namespace

SteamNetworkingIPAddr parseEndpoint(const char* value)
{
    constexpr auto error = "Expected a numeric UDP endpoint address:port or [IPv6]:port";
    const std::string_view text{value ? value : ""};
    const auto separator = text.rfind(':');
    if (text.size() >= SteamNetworkingIPAddr::k_cchMaxString || separator == std::string_view::npos ||
        separator == 0 || text.find_first_not_of("0123456789abcdefABCDEF.:[]") != std::string_view::npos) {
        throw std::invalid_argument{error};
    }
    // GNS's sscanf-based IPv4 parser accepts trailing text and signed octets.
    // Check field lengths before handing it any untrusted decimal integers.
    const auto host = text.substr(0, separator);
    if (!host.starts_with('[')) {
        auto remaining = host;
        for (int i = 0; i < 4; ++i) {
            const auto dot = remaining.find('.');
            const auto field = remaining.substr(0, dot);
            if ((dot == std::string_view::npos) != (i == 3) || field.empty() || field.size() > 3 ||
                field.find_first_not_of("0123456789") != std::string_view::npos) {
                throw std::invalid_argument{error};
            }
            if (i != 3) {
                remaining.remove_prefix(dot + 1);
            }
        }
    } else if (!host.ends_with(']')) {
        throw std::invalid_argument{error};
    }
    std::uint16_t port{};
    const auto end = text.data() + text.size();
    const auto [last, status] = std::from_chars(text.data() + separator + 1, end, port);
    SteamNetworkingIPAddr endpoint{};
    if (status != std::errc{} || last != end || !port || !endpoint.ParseString(value) || endpoint.m_port != port) {
        throw std::invalid_argument{error};
    }
    return endpoint;
}

Transport::Runtime::Runtime()
{
    if (runtimeActive.test_and_set()) {
        throw std::logic_error{"Only one GNS transport may own the runtime"};
    }
    SteamDatagramErrMsg error{};
    if (!GameNetworkingSockets_Init(nullptr, error)) {
        runtimeActive.clear();
        throw std::runtime_error{error};
    }
}

Transport::Runtime::~Runtime()
{
    GameNetworkingSockets_Kill();
    runtimeActive.clear();
}

Transport::Transport() : sockets_(SteamNetworkingSockets())
{
    if (!SteamNetworkingUtils()->SetGlobalCallback_SteamNetConnectionStatusChanged(statusChanged)) {
        throw std::runtime_error{"GameNetworkingSockets callback setup failed"};
    }
    group_ = sockets_->CreatePollGroup();
    if (group_ == k_HSteamNetPollGroup_Invalid) {
        throw std::runtime_error{"GameNetworkingSockets could not create a poll group"};
    }
}

Transport::~Transport()
{
    for (const auto& peer : peers_) {
        if (peer.id != invalidConnection) {
            sockets_->CloseConnection(peer.id, 0, "application exiting", false);
        }
    }
    if (listener_ != k_HSteamListenSocket_Invalid) {
        sockets_->CloseListenSocket(listener_);
    }
    sockets_->DestroyPollGroup(group_);
}

std::string Transport::listen(const SteamNetworkingIPAddr& endpoint)
{
    if (listener_ != k_HSteamListenSocket_Invalid || peers_.front().id != invalidConnection) {
        throw std::logic_error{"Transport already has a listener or outbound connection"};
    }
    listener_ = sockets_->CreateListenSocketIP(endpoint, static_cast<int>(options.size()), options.data());
    SteamNetworkingIPAddr bound{};
    if (listener_ == k_HSteamListenSocket_Invalid || !sockets_->GetListenSocketAddress(listener_, &bound)) {
        throw std::runtime_error{"GameNetworkingSockets could not bind the configured UDP endpoint"};
    }
    std::array<char, SteamNetworkingIPAddr::k_cchMaxString> address{};
    bound.ToString(address.data(), address.size(), true);
    return address.data();
}

Connection Transport::connect(const SteamNetworkingIPAddr& endpoint)
{
    if (listener_ != k_HSteamListenSocket_Invalid || peers_.front().id != invalidConnection) {
        throw std::logic_error{"Transport already has a listener or outbound connection"};
    }
    const auto connection = sockets_->ConnectByIPAddress(endpoint, static_cast<int>(options.size()), options.data());
    if (connection == invalidConnection || !adopt(connection, false)) {
        throw std::runtime_error{"GameNetworkingSockets failed to start a UDP connection"};
    }
    return connection;
}

bool Transport::adopt(Connection connection, bool incoming) noexcept
{
    const auto slot = std::ranges::find(peers_, invalidConnection, &Peer::id);
    if (slot == peers_.end() || (incoming && sockets_->AcceptConnection(connection) != k_EResultOK) ||
        !sockets_->SetConnectionPollGroup(connection, group_)) {
        sockets_->CloseConnection(connection, 0, "connection not admitted", false);
        return false;
    }
    slot->id = connection;
    if (incoming) {
        slot->deadline = core::MonotonicClock::now() + authorizationTimeout;
    }
    return true;
}

bool Transport::owns(Connection connection) const noexcept
{
    return connection != invalidConnection && std::ranges::find(peers_, connection, &Peer::id) != peers_.end();
}

bool Transport::connected(Connection connection) const noexcept
{
    SteamNetConnectionInfo_t info{};
    return owns(connection) && sockets_->GetConnectionInfo(connection, &info) &&
           info.m_eState == k_ESteamNetworkingConnectionState_Connected;
}

void Transport::authorize(Connection connection) noexcept
{
    if (const auto peer = std::ranges::find(peers_, connection, &Peer::id); peer != peers_.end()) {
        peer->deadline.reset();
    }
}

void Transport::close(Connection connection, const char* reason, bool linger, CloseCode code) noexcept
{
    const auto peer = std::ranges::find(peers_, connection, &Peer::id);
    if (connection != invalidConnection && peer != peers_.end()) {
        sockets_->CloseConnection(connection, static_cast<int>(code), reason, linger);
        *peer = {};
    }
}

void Transport::statusChanged(SteamNetConnectionStatusChangedCallback_t* event) noexcept
{
    if (!callbackReceiver) {
        return;
    }
    auto& self = *callbackReceiver;
    const auto connection = event->m_hConn;
    const auto state = event->m_info.m_eState;
    if (state == k_ESteamNetworkingConnectionState_Connecting &&
        event->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid) {
        if (self.admissions_ >= maxTransportPeers || event->m_info.m_hListenSocket != self.listener_) {
            self.sockets_->CloseConnection(connection, 0, "admission limit reached", false);
            ++self.diagnostics_.rejectedConnections;
        } else {
            ++self.admissions_;
            if (!self.adopt(connection, true)) {
                ++self.diagnostics_.rejectedConnections;
            }
        }
    } else if (state == k_ESteamNetworkingConnectionState_ClosedByPeer ||
               state == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
        if (state == k_ESteamNetworkingConnectionState_ClosedByPeer && self.owns(connection)) {
            ++self.diagnostics_.closedByPeer;
            self.diagnostics_.lastPeerClose = PeerClose{connection, event->m_info.m_eEndReason};
        }
        self.close(connection, "connection ended");
    }
}

void Transport::pump(const std::function<void(Received)>& handler)
{
    const PumpScope scope{*this};
    const auto now = core::MonotonicClock::now();
    for (const auto& peer : peers_) {
        if (peer.deadline && now >= *peer.deadline) {
            close(peer.id, "session admission timed out");
            ++diagnostics_.expiredConnections;
        }
    }
    admissions_ = 0;
    sockets_->RunCallbacks();
    auto remaining = maxBytesPerPump;
    for (int i = 0; i < maxMessagesPerPump && remaining >= maxTransportMessageBytes; ++i) {
        SteamNetworkingMessage_t* pending{};
        const int count = sockets_->ReceiveMessagesOnPollGroup(group_, &pending, 1);
        if (count < 0) {
            throw std::runtime_error{"Receiving direct UDP messages failed"};
        }
        if (count == 0) {
            break;
        }
        const auto release = [](SteamNetworkingMessage_t* message) { message->Release(); };
        const std::unique_ptr<SteamNetworkingMessage_t, decltype(release)> message{pending, release};
        if (!owns(message->m_conn)) {
            continue;
        }
        if (message->m_cbSize <= 0 || static_cast<std::size_t>(message->m_cbSize) > maxTransportMessageBytes) {
            ++diagnostics_.invalidMessages;
            close(message->m_conn, "invalid message size");
            continue;
        }
        const auto size = static_cast<std::size_t>(message->m_cbSize);
        remaining -= size;
        ++diagnostics_.receivedMessages;
        diagnostics_.receivedBytes += size;
        handler({message->m_conn, {static_cast<const std::byte*>(message->m_pData), size},
                 (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0,
                 std::chrono::microseconds{message->m_usecTimeReceived}});
    }
}

bool Transport::send(Connection connection, std::span<const std::byte> bytes, bool reliable)
{
    if (bytes.empty() || bytes.size() > maxTransportMessageBytes) {
        throw std::invalid_argument{"Invalid direct UDP message size"};
    }
    const auto flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoDelay;
    const auto result = owns(connection)
        ? sockets_->SendMessageToConnection(connection, bytes.data(), static_cast<std::uint32_t>(bytes.size()), flags, nullptr)
        : k_EResultNoConnection;
    if (result == k_EResultOK) {
        ++diagnostics_.sentMessages;
        diagnostics_.sentBytes += bytes.size();
        return true;
    }
    if (!reliable && (result == k_EResultIgnored || result == k_EResultLimitExceeded)) {
        ++diagnostics_.droppedUnreliable;
    } else {
        ++diagnostics_.failedSends;
    }
    return false;
}

std::optional<ConnectionStats> Transport::stats(Connection connection) const noexcept
{
    SteamNetConnectionRealTimeStatus_t status{};
    if (!owns(connection) || sockets_->GetConnectionRealTimeStatus(connection, &status, 0, nullptr) != k_EResultOK) {
        return std::nullopt;
    }
    return ConnectionStats{status.m_nPing, status.m_cbPendingReliable, status.m_cbPendingUnreliable,
                           status.m_cbSentUnackedReliable, status.m_flOutBytesPerSec};
}

} // namespace kinetik::network
