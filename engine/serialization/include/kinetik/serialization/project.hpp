#pragma once

#include <kinetik/core/uuid.hpp>

#include <filesystem>

namespace kinetik::serialization {

// Owned native absolute paths. The manifest contains only the stable UUID and
// schema version. The two content directories are relative to its location.
struct Project {
    core::Uuid id;
    std::filesystem::path file;
    std::filesystem::path assets;
    std::filesystem::path maps;
};

// Both operations are synchronous and throw std::runtime_error for invalid
// input or I/O failure. The caller controls the parent directory and must
// prevent concurrent replacement of path components during access.
// Creation publishes a new directory without replacing an existing entry.
[[nodiscard]] Project createProject(const std::filesystem::path& directory, const core::Uuid& id);
[[nodiscard]] Project loadProject(const std::filesystem::path& file);

} // namespace kinetik::serialization
