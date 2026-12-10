#include <kinetik/core/log.hpp>
#include <kinetik/core/version.hpp>

#include <cstdlib>
#include <exception>
#include <format>

int main() try
{
    using namespace kinetik::core;
    return writeLog(*stdout, LogLevel::info, std::format("KinetiK Sandbox {}", version()))
        ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    static_cast<void>(kinetik::core::writeLog(*stderr, kinetik::core::LogLevel::error, error.what()));
    return EXIT_FAILURE;
}
