#pragma once

#include <cstdio>
#include <string_view>

namespace kinetik::core {

enum class LogLevel {
    info,
    error,
};

// Writes and flushes one diagnostic. The caller owns the open output stream
// and supplies UTF-8 text. False indicates that the line could not be written.
[[nodiscard]] bool writeLog(std::FILE& output, LogLevel level, std::string_view message) noexcept;

} // namespace kinetik::core
