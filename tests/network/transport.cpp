#include "transport.hpp"

#include <steam/isteamnetworkingutils.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>

namespace kinetik::network_test {
namespace {

// GameNetworkingSockets invokes callbacks synchronously in RunCallbacks().
thread_local Transport* callbackReceiver{};

struct CallbackScope final {
    explicit CallbackScope(Transport& receiver) { callbackReceiver = &receiver; }
    ~CallbackScope() { callbackReceiver = nullptr; }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;
};

constexpr auto invalidConnection = k_HSteamNetConnection_Invalid;
constexpr int maxMessagesPerPump = 64;

} // namespace

bool reliableMessage(const Message& message)
{
    return !std::holds_alternative<Input>(message) && !std::holds_alternative<Snapshot>(message);
}

SteamNetworkingIPAddr parseEndpoint(const char* value)
{
    SteamNetworkingIPAddr endpoint{};
    if (!endpoint.ParseString(value) || endpoint.m_port == 0) {
        throw std::runtime_error("expected a numeric UDP endpoint address:port or [IPv6]:port");
    }
    return endpoint;
}

Transport::Runtime::Runtime()
{
    SteamDatagramErrMsg error{};
    if (!GameNetworkingSockets_Init(nullptr, error)) {
        throw std::runtime_error(error);
    }
}

Transport::Runtime::~Runtime()
{
    GameNetworkingSockets_Kill();
}

Transport::Transport() : sockets_(SteamNetworkingSockets())
{
    auto* utils = SteamNetworkingUtils();
    // A test-scene transport with no accounts or CA. Production trust is a separate §42 gate.
    if (!utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 1) ||
        !utils->SetGlobalCallback_SteamNetConnectionStatusChanged(statusChanged)) {
        throw std::runtime_error("GameNetworkingSockets configuration failed");
    }
    group_ = sockets_->CreatePollGroup();
    if (group_ == k_HSteamNetPollGroup_Invalid) {
        throw std::runtime_error("GameNetworkingSockets could not create a poll group");
    }
}

Transport::~Transport()
{
    for (const auto connection : connections_) {
        if (connection != invalidConnection) {
            sockets_->CloseConnection(connection, 0, "application exiting", false);
        }
    }
    if (listener_ != k_HSteamListenSocket_Invalid) {
        sockets_->CloseListenSocket(listener_);
    }
    sockets_->DestroyPollGroup(group_);
}

std::string Transport::listen(const SteamNetworkingIPAddr& endpoint)
{
    listener_ = sockets_->CreateListenSocketIP(endpoint, 0, nullptr);
    SteamNetworkingIPAddr bound{};
    if (listener_ == k_HSteamListenSocket_Invalid || !sockets_->GetListenSocketAddress(listener_, &bound)) {
        throw std::runtime_error("GameNetworkingSockets could not bind the configured UDP endpoint");
    }
    std::array<char, SteamNetworkingIPAddr::k_cchMaxString> address{};
    bound.ToString(address.data(), address.size(), true);
    return address.data();
}

Connection Transport::connect(const SteamNetworkingIPAddr& endpoint)
{
    const auto connection = sockets_->ConnectByIPAddress(endpoint, 0, nullptr);
    if (connection == invalidConnection) {
        throw std::runtime_error("GameNetworkingSockets failed to start a UDP connection");
    }
    if (!adopt(connection)) {
        throw std::runtime_error("GameNetworkingSockets failed to add a connection to the poll group");
    }
    return connection;
}

bool Transport::adopt(Connection connection)
{
    const auto slot = std::ranges::find(connections_, invalidConnection);
    if (slot == connections_.end() || !sockets_->SetConnectionPollGroup(connection, group_)) {
        sockets_->CloseConnection(connection, 0, "session capacity reached", false);
        return false;
    }
    *slot = connection;
    return true;
}

bool Transport::connected(Connection connection) const
{
    SteamNetConnectionInfo_t info{};
    return sockets_->GetConnectionInfo(connection, &info) && info.m_eState == k_ESteamNetworkingConnectionState_Connected;
}

bool Transport::owns(Connection connection) const
{
    return connection != invalidConnection && std::ranges::find(connections_, connection) != connections_.end();
}

void Transport::close(Connection connection, const char* reason, bool linger)
{
    if (const auto slot = std::ranges::find(connections_, connection); slot != connections_.end() &&
        connection != invalidConnection) {
        sockets_->CloseConnection(connection, 0, reason, linger);
        *slot = invalidConnection;
    }
}

void Transport::statusChanged(SteamNetConnectionStatusChangedCallback_t* event) noexcept
{
    if (auto* self = callbackReceiver) {
        if (self->eventCount_ < self->events_.size()) {
            self->events_[self->eventCount_++] = *event;
        } else {
            self->eventOverflow_ = true;
        }
    }
}

void Transport::updateConnection(const SteamNetConnectionStatusChangedCallback_t& event)
{
    const auto connection = event.m_hConn;
    const auto state = event.m_info.m_eState;
    if (state == k_ESteamNetworkingConnectionState_Connecting &&
        event.m_info.m_hListenSocket != k_HSteamListenSocket_Invalid) {
        if (sockets_->AcceptConnection(connection) == k_EResultOK) {
            adopt(connection);
        } else {
            sockets_->CloseConnection(connection, 0, "accept failed", false);
        }
    } else if (state == k_ESteamNetworkingConnectionState_ClosedByPeer ||
               state == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
        close(connection, "connection ended");
    }
}

void Transport::pump(const std::function<void(Received)>& handler)
{
    eventCount_ = 0;
    eventOverflow_ = false;
    {
        const CallbackScope scope{*this};
        sockets_->RunCallbacks();
    }
    if (eventOverflow_) {
        throw std::runtime_error("connection callback capacity exceeded");
    }
    for (std::size_t index = 0; index < eventCount_; ++index) {
        updateConnection(events_[index]);
    }
    for (int processed = 0; processed < maxMessagesPerPump; ++processed) {
        SteamNetworkingMessage_t* pending{};
        const int count = sockets_->ReceiveMessagesOnPollGroup(group_, &pending, 1);
        if (count < 0) {
            throw std::runtime_error("receiving direct UDP messages failed");
        }
        if (count == 0) {
            break;
        }
        const auto release = [](SteamNetworkingMessage_t* message) { message->Release(); };
        const std::unique_ptr<SteamNetworkingMessage_t, decltype(release)> message{pending, release};
        const auto bytes = std::span{static_cast<const std::byte*>(message->m_pData),
                                     static_cast<std::size_t>(message->m_cbSize)};
        Received received{message->m_conn, decode(bytes), (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0};
        if (received.message && received.reliable != reliableMessage(*received.message)) {
            received.message.reset();
        }
        handler(std::move(received));
    }
}

void Transport::send(Connection connection, const Message& message)
{
    const auto packet = encode(message);
    const bool reliable = reliableMessage(message);
    const auto flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoDelay;
    const auto result = sockets_->SendMessageToConnection(connection, packet.bytes.data(),
                                                           static_cast<std::uint32_t>(packet.size), flags, nullptr);
    if (result != k_EResultOK && !(result == k_EResultIgnored && !reliable)) {
        throw std::runtime_error("sending direct UDP message failed: " + std::to_string(result));
    }
}

} // namespace kinetik::network_test
