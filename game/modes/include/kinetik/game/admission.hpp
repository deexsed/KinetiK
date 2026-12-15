#pragma once

#include <kinetik/game/lineup.hpp>

namespace kinetik::game {

// A single match's driver roster. Only verifiers are retained on the server.
// Observers use the public lineup revision, never a driver's ticket.
struct Admission {
    core::Uuid matchId;
    std::map<std::uint32_t, serialization::Revision> verifiers;

    [[nodiscard]] bool accepts(std::uint32_t seat, const serialization::Revision& proof) const noexcept;
};

// Synchronous, bounded file reads. A ticket contains 32 bytes encoded as 64
// lowercase hex digits, optionally followed by LF. Files are operator-owned.
// Invalid input throws std::invalid_argument without quoting secret data.
[[nodiscard]] Admission loadAdmission(const std::filesystem::path& file,
                                      const serialization::MapPackage& map, const Lineup& lineup);
[[nodiscard]] serialization::Revision ticketProof(const std::filesystem::path& file, const Lineup& lineup);
// Consumes a single in-memory ticket without persisting it to a user profile.
[[nodiscard]] serialization::Revision proofFor(const Lineup& lineup, std::string_view secret);

} // namespace kinetik::game
