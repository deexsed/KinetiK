#include <kinetik/core/log.hpp>

#include <print>

namespace kinetik::core {

bool writeLog(std::FILE& output, LogLevel level, std::string_view message) noexcept
{
    try {
        const auto label = level == LogLevel::info ? "info" : "error";
        std::println(&output, "[{}] {}", label, message);
        return std::fflush(&output) == 0;
    } catch (...) {
        return false;
    }
}

} // namespace kinetik::core
