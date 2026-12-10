#pragma once

#include "wire.hpp"

#include <steam/steamnetworkingsockets.h>

#include <array>
#include <functional>
#include <string>

namespace kinetik::network_test {

using Connection = HSteamNetConnection;

struct Received {
    Connection connection;
    std::optional<Message> message;
    bool reliable;
};

// One transport per process. Call every operation on the application thread.
class Transport final {
public:
    Transport();
    ~Transport();
    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    [[nodiscard]] std::string listen(const SteamNetworkingIPAddr& endpoint);
    [[nodiscard]] Connection connect(const SteamNetworkingIPAddr& endpoint);
    [[nodiscard]] bool owns(Connection connection) const;
    [[nodiscard]] bool connected(Connection connection) const;
    void close(Connection connection, const char* reason, bool linger = false);
    void pump(const std::function<void(Received)>& handler);
    void send(Connection connection, const Message& message);

private:
    // Initializes the runtime before the other members are touched, including on exceptions.
    struct Runtime {
        Runtime();
        ~Runtime();
    } runtime_;

    static void statusChanged(SteamNetConnectionStatusChangedCallback_t* event) noexcept;
    void updateConnection(const SteamNetConnectionStatusChangedCallback_t& event);
    bool adopt(Connection connection);

    ISteamNetworkingSockets* sockets_;
    HSteamNetPollGroup group_{};
    HSteamListenSocket listener_{};
    std::array<Connection, 8> connections_{};
    std::array<SteamNetConnectionStatusChangedCallback_t, 64> events_{};
    std::size_t eventCount_{};
    bool eventOverflow_{};
};

[[nodiscard]] SteamNetworkingIPAddr parseEndpoint(const char* value);
[[nodiscard]] bool reliableMessage(const Message& message);

} // namespace kinetik::network_test
