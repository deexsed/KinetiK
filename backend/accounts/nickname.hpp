#pragma once

#include <string_view>

namespace kinetik::backend {

// The client can preflight the same UTF-8 input policy as the server.
// No silent normalization, token interpretation or locale-dependent decoding.
[[nodiscard]] bool validNickname(std::string_view name);
[[nodiscard]] bool validPassword(std::string_view password) noexcept;

} // namespace kinetik::backend
