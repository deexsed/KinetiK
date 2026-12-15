#pragma once
#include <filesystem>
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
// Main thread, after verifying the installation and receiving an assignment.
[[nodiscard]] Report play(const Match& match);
}
