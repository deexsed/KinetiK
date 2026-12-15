#pragma once

#include "match.pb.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace kinetik::results {

inline constexpr char endpoint[] = "/internal/v1/match-results";
inline constexpr char mediaType[] = "application/x-protobuf";
inline constexpr std::size_t maxPayloadBytes = 16'384;
inline constexpr std::size_t maxReceiptBytes = 128;
inline constexpr unsigned maxSeat = 4'096u;

// Accepts only canonical v1 binary payloads. Invalid input throws std::invalid_argument.
[[nodiscard]] v1::MatchResult parseResult(std::string_view wire);

// Bind the accepted binary payload to its raw 16-byte match ID.
[[nodiscard]] std::string makeReceipt(std::string_view matchId, std::string_view wire);

} // namespace kinetik::results
