#pragma once

#include <steam/isteamnetworkingutils.h>

#include <stdexcept>

namespace kinetik::network::test {

// Test client only. Configure once after constructing the client, before the first pump.
// The standalone GNS 1.6.1 packet simulator is process-wide and exposes no seed.
inline void enableImpairment()
{
    auto* utils = SteamNetworkingUtils();
    const auto integer = [utils](ESteamNetworkingConfigValue option, int value) {
        if (!utils->SetGlobalConfigValueInt32(option, value)) {
            throw std::runtime_error{"Cannot configure GNS test packet delay"};
        }
    };
    const auto both = [utils](ESteamNetworkingConfigValue send, ESteamNetworkingConfigValue receive, float value) {
        if (!utils->SetGlobalConfigValueFloat(send, value) || !utils->SetGlobalConfigValueFloat(receive, value)) {
            throw std::runtime_error{"Cannot configure GNS test packet impairment"};
        }
    };
    integer(k_ESteamNetworkingConfig_FakePacketLag_Send, 50);
    integer(k_ESteamNetworkingConfig_FakePacketLag_Recv, 50);
    both(k_ESteamNetworkingConfig_FakePacketLoss_Send, k_ESteamNetworkingConfig_FakePacketLoss_Recv, 1);
    both(k_ESteamNetworkingConfig_FakePacketJitter_Send_Avg, k_ESteamNetworkingConfig_FakePacketJitter_Recv_Avg, 5);
    both(k_ESteamNetworkingConfig_FakePacketJitter_Send_Max, k_ESteamNetworkingConfig_FakePacketJitter_Recv_Max, 20);
    both(k_ESteamNetworkingConfig_FakePacketJitter_Send_Pct, k_ESteamNetworkingConfig_FakePacketJitter_Recv_Pct, 75);
    both(k_ESteamNetworkingConfig_FakePacketReorder_Send, k_ESteamNetworkingConfig_FakePacketReorder_Recv, 5);
    integer(k_ESteamNetworkingConfig_FakePacketReorder_Time, 45);
    both(k_ESteamNetworkingConfig_FakePacketDup_Send, k_ESteamNetworkingConfig_FakePacketDup_Recv, 2);
    integer(k_ESteamNetworkingConfig_FakePacketDup_TimeMax, 15);
}

} // namespace kinetik::network::test
