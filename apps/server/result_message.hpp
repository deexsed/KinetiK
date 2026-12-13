#pragma once

#include "match_result.hpp"

#include <string>

namespace kinetik::server {

[[nodiscard]] std::string resultMessage(const MatchResult& result);

} // namespace kinetik::server
