#pragma once

#include <kinetik/core/uuid.hpp>

#include <compare>
#include <filesystem>
#include <span>
#include <vector>

namespace kinetik::forge {

struct AssetUuid {
    core::Uuid value;
    auto operator<=>(const AssetUuid&) const = default;
};

struct AssetRecord {
    AssetUuid id;
    std::filesystem::path source; // Native path relative to the scanned root.
};

class AssetRegistry {
public:
    // Builds a read-only snapshot. Throws on filesystem errors or invalid,
    // orphaned, or duplicate metadata. Keep the source tree stable during scan.
    [[nodiscard]] static AssetRegistry scan(const std::filesystem::path& root);

    // Views refer to the snapshot and remain valid until it moves or is destroyed.
    // Records are sorted by UUID. A missing UUID returns nullptr.
    [[nodiscard]] std::span<const AssetRecord> assets() const noexcept { return assets_; }
    [[nodiscard]] const AssetRecord* find(AssetUuid id) const noexcept;

private:
    std::vector<AssetRecord> assets_;
};

// Registers a regular file beneath root, or reads its existing UUID.
// Concurrent registrations of the same source converge on the published UUID.
// Throws on filesystem errors or invalid paths or metadata.
[[nodiscard]] AssetUuid registerAsset(const std::filesystem::path& root,
                                      const std::filesystem::path& relativeSource);

} // namespace kinetik::forge
