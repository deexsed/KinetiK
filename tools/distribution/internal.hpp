#pragma once

#include <kinetik/release.hpp>

#include <stdexcept>
#include <span>
#include <string_view>

namespace kinetik::distribution {

namespace fs = std::filesystem;
inline constexpr std::size_t maxEnvelope = 64 * 1024;
inline constexpr std::string_view manifestName = "release.krel";

inline void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error{message};
}

[[nodiscard]] bool validChannel(std::string_view channel);
[[nodiscard]] std::span<const std::string_view> inventory();
[[nodiscard]] bool matches(const fs::path& path, const File& file);
[[nodiscard]] Release authenticate(std::string_view envelope);
[[nodiscard]] std::string readSmall(const fs::path& path, std::size_t limit);
void checkDirectory(const fs::path& directory);
void checkFile(const fs::path& path);
void checkTree(const fs::path& root);

} // namespace kinetik::distribution
