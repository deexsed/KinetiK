#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace kinetik::network {

// Accept ASCII command modes and numeric endpoints from native argv. Keep file paths native.
// Reject control characters, embedded NULs and non-ASCII input before calling a C API.
[[nodiscard]] inline std::string asciiArgument(std::basic_string_view<std::filesystem::path::value_type> value)
{
    std::string result;
    result.reserve(value.size());
    for (const auto unit : value) {
        if (static_cast<unsigned>(unit) < 0x20u || static_cast<unsigned>(unit) > 0x7eu) {
            throw std::invalid_argument{"Expected an ASCII mode or a numeric IP address with a port"};
        }
        result.push_back(static_cast<char>(unit));
    }
    return result;
}

} // namespace kinetik::network
