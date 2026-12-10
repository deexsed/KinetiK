#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace kinetik::core {

namespace detail {
inline constexpr std::string_view hexDigits = "0123456789abcdef";
}

// Formats bytes as two lowercase hexadecimal digits each, in input order.
[[nodiscard]] inline std::string lowercaseHex(std::span<const std::byte> bytes)
{
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        const auto value = std::to_integer<unsigned>(byte);
        text.push_back(detail::hexDigits[value >> 4]);
        text.push_back(detail::hexDigits[value & 15]);
    }
    return text;
}

} // namespace kinetik::core
