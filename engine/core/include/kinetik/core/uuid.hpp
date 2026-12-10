#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace kinetik::core {

// UUID bytes follow the order of hexadecimal pairs in the canonical text.
using Uuid = std::array<std::byte, 16>;

// Accepts a nonzero UUID in lowercase 8-4-4-4-12 form. Throws std::runtime_error otherwise.
[[nodiscard]] Uuid parseUuid(std::string_view text);
[[nodiscard]] std::string uuidString(const Uuid& uuid);

} // namespace kinetik::core
