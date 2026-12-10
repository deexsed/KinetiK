#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <vector>

namespace kinetik::core {

enum class FileReadError {
    openFailed,
    sizeOutOfBounds,
    incompleteRead,
};

// Uses the platform's native path type and checks the inclusive byte limits
// before allocating. Allocation failures propagate to the caller.
[[nodiscard]] std::expected<std::vector<std::byte>, FileReadError> readBoundedFile(
    const std::filesystem::path& path, std::size_t minimumBytes, std::size_t maximumBytes);

} // namespace kinetik::core
