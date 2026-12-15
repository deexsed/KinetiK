#pragma once

#include <result_contract.hpp>

namespace kinetik::backend {

enum class SaveResult { accepted, conflict };

// Store the validated result and reward registered seats atomically.
// wire must be the canonical protobuf from which result was parsed.
// Accepted means the exact record is committed. Storage failures throw.
[[nodiscard]] SaveResult saveResult(const results::v1::MatchResult& result, std::string_view wire);

} // namespace kinetik::backend
