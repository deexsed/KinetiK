#pragma once

#include <string_view>

namespace kinetik::backend {

enum class SaveResult { accepted, conflict };

// Store a validated test-session result using the libpq environment. matchId
// contains the 16 UUID bytes in network order. wire is the canonical protobuf.
// Accepted means the exact record is committed. Storage failures throw.
[[nodiscard]] SaveResult saveResult(std::string_view matchId, std::string_view wire);

} // namespace kinetik::backend
