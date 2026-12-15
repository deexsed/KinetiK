#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace kinetik::distribution {

struct File {
    std::string hash;
    std::uint64_t bytes;
    std::string path;
};

struct Release {
    std::string channel;
    std::uint64_t generation{};
    std::string version;
    std::uint32_t protocol{};
    std::vector<File> files;
};

// Verify the publisher signature, public layout, size and SHA-256 of every file.
// root is the directory containing the executable. Throws on any deviation.
// The caller must prevent untrusted concurrent writes to the installation.
[[nodiscard]] Release verify(const std::filesystem::path& root);

} // namespace kinetik::distribution
