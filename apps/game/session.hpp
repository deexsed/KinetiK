#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <cstdint>

namespace kinetik::client {
struct Match {
    std::filesystem::path root;
    std::string map, revision, endpoint, lineup, ticket;
    std::uint32_t seat;
    bool diagnostics{};
};
struct Report {
    unsigned frames{};
    unsigned p95Us{};
    bool finished{};
};
// Synchronous on the UI thread. Hide the lobby only after the game window
// becomes visible so Windows can transfer focus within the application.
[[nodiscard]] Report play(const Match& match, std::function<void()> onWindowShown);
}
