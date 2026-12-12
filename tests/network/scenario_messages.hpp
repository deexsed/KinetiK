#pragma once

#include "wire.hpp"

#include <kinetik/network/transport.hpp>

#include <stdexcept>

namespace kinetik::network_test {

using network::Connection;
using network::parseEndpoint;
using network::Received;
using network::Transport;

[[nodiscard]] inline bool reliableMessage(const Message& message)
{
    return !std::holds_alternative<Input>(message) && !std::holds_alternative<Snapshot>(message);
}

[[nodiscard]] inline std::optional<Message> decodeMessage(Received received)
{
    auto message = decode(received.bytes);
    if (message && received.reliable != reliableMessage(*message)) {
        message.reset();
    }
    return message;
}

inline void sendMessage(Transport& transport, Connection connection, const Message& message)
{
    const auto packet = encode(message);
    const auto reliable = reliableMessage(message);
    if (!transport.send(connection, std::span{packet.bytes}.first(packet.size), reliable) && reliable) {
        throw std::runtime_error{"Could not queue a reliable scenario message"};
    }
}

} // namespace kinetik::network_test
