#pragma once

#include <kinetik/network/transport.hpp>

#include <random>
#include <stdexcept>
#include <string>

namespace kinetik::network::test {

inline std::string bindLoopback(Transport& transport)
{
    // GNS requires an explicit nonzero listen port.
    std::random_device random;
    std::uniform_int_distribution<unsigned> ports{30000, 49000};
    for (unsigned attempt = 0;; ++attempt) {
        SteamNetworkingIPAddr local{};
        local.SetIPv4(0x7f000001, static_cast<std::uint16_t>(ports(random)));
        try {
            return transport.listen(local);
        } catch (const std::runtime_error&) {
            if (attempt == 7) throw;
        }
    }
}

} // namespace kinetik::network::test
