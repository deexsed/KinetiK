#pragma once

#include <kinetik/serialization/map_package.hpp>

#include <future>
#include <memory>

namespace kinetik::serialization {

enum class KpakCodec { none, lz4, zstd };

// Reads either a compiled map directory or a KPAK. Index arguments refer to
// manifest arrays. Each read returns validated bytes and honors the caller's
// remaining byte budget in addition to the format's per-resource limits.
// I/O, identity, bounds and format failures throw std::runtime_error.
class MapSource final {
public:
    MapSource(const std::filesystem::path& path, MapTarget expectedTarget);
    [[nodiscard]] const MapPackage& manifest() const noexcept;
    [[nodiscard]] CollisionAsset collision() const;
    [[nodiscard]] std::vector<std::byte> mesh(std::size_t index, std::size_t remaining) const;
    [[nodiscard]] std::vector<std::byte> texture(std::size_t index, std::size_t remaining) const;

    // The asynchronous operation keeps this source's data and file alive.
    // The caller controls concurrency by limiting outstanding futures.
    // get() propagates read errors. Releasing the last future waits for completion.
    [[nodiscard]] std::future<std::vector<std::byte>> meshAsync(std::size_t index, std::size_t remaining) const;

private:
    struct Storage;
    std::shared_ptr<Storage> storage_;
};

// Writes a new staging file from a private Forge output directory. The caller
// owns staging cleanup and publishes only after success. Does not overwrite.
// Borrows all inputs synchronously. I/O and format errors throw std::runtime_error.
void writeKpak(const std::filesystem::path& directory, const std::filesystem::path& staging,
               MapTarget target, KpakCodec codec);

} // namespace kinetik::serialization
