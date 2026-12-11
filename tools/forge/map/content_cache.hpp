#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kinetik::forge {

using ContentCacheKey = std::array<std::byte, 32>;

struct CompileRecipe {
    std::string_view importerVersion;
    std::string_view compilerVersion;
    std::string_view runtimeSchemaVersion;
    std::string_view settings;
    std::string_view target;
};

struct CacheArtifact {
    std::string name; // Logical basename. The cache never interprets it as a path.
    std::vector<std::byte> bytes;

    bool operator==(const CacheArtifact&) const = default;
};

// Hashes the recipe, source contents and ordered dependencies with BLAKE3.
// inputs[0] holds the source, followed by dependency bytes in source-defined order.
// All views are borrowed for this synchronous call. No filesystem data is read.
[[nodiscard]] ContentCacheKey contentCacheKey(const CompileRecipe& recipe,
                                             std::span<const std::span<const std::byte>> inputs);

// A missing, damaged or out-of-bounds entry is a cache miss.
[[nodiscard]] std::optional<std::vector<CacheArtifact>> loadCachedArtifacts(
    const std::filesystem::path& root, const ContentCacheKey& key);

// Publishes a complete entry atomically. Names must be distinct, sorted and use
// lowercase ASCII letters, digits, dots, underscores or hyphens. Returns false
// for an entry that exceeds cache limits. Invalid names and I/O failures throw.
bool storeCachedArtifacts(const std::filesystem::path& root, const ContentCacheKey& key,
                          std::span<const CacheArtifact> artifacts);

} // namespace kinetik::forge
