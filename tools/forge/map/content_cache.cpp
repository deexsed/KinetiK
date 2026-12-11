#include "content_cache.hpp"

#include "../pending_file.hpp"

#include <kinetik/core/file.hpp>
#include <kinetik/core/hex.hpp>

#include <blake3.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <stdexcept>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <memory>
#endif

namespace kinetik::forge {
namespace {

constexpr std::string_view magic = "KFC1";
constexpr std::size_t fixedEntryBytes = magic.size() + 2 * ContentCacheKey{}.size() + sizeof(std::uint32_t);
constexpr std::size_t maxEntryBytes = 256 * 1024 * 1024;
constexpr std::size_t maxArtifactBytes = 64 * 1024 * 1024;
constexpr std::size_t maxArtifacts = 512;
constexpr std::size_t maxNameBytes = 80;
static_assert(ContentCacheKey{}.size() == BLAKE3_OUT_LEN);

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span{text.data(), text.size()});
}

template<class UInt>
std::array<std::byte, sizeof(UInt)> littleEndian(UInt value)
{
    std::array<std::byte, sizeof(UInt)> bytes{};
    for (auto& byte : bytes) {
        byte = static_cast<std::byte>(value & 0xff);
        value >>= 8;
    }
    return bytes;
}

std::uint32_t readU32(std::span<const std::byte, sizeof(std::uint32_t)> bytes)
{
    std::uint32_t value{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        value |= std::to_integer<std::uint32_t>(bytes[i]) << (8 * i);
    }
    return value;
}

void hashBytes(blake3_hasher& hash, std::span<const std::byte> bytes)
{
    blake3_hasher_update(&hash, bytes.data(), bytes.size());
}

ContentCacheKey finishHash(const blake3_hasher& hash)
{
    ContentCacheKey digest{};
    blake3_hasher_finalize(&hash, reinterpret_cast<std::uint8_t*>(digest.data()), digest.size());
    return digest;
}

std::filesystem::path cachePath(const std::filesystem::path& root, const ContentCacheKey& key)
{
    return root / (core::lowercaseHex(key) + ".kfc");
}

bool validName(std::string_view name)
{
    return !name.empty() && name.size() <= maxNameBytes && name != "." && name != ".." &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") == std::string_view::npos;
}

void writeBytes(std::ofstream& output, std::span<const std::byte> bytes)
{
    if (!bytes.empty()) {
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
}

#ifdef _WIN32
HANDLE openCacheLock(const std::filesystem::path& root)
{
    const auto path = root / L".forge.lock";
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw std::runtime_error{"Cannot open Forge cache lock (Windows error " + std::to_string(GetLastError()) + ")"};
    }
    return handle;
}

// Windows replacement cannot rename over an entry held open by a reader.
// Each key locks one byte of a common lock file. Lock offsets never allocate data.
class CacheEntryLock final {
public:
    CacheEntryLock(const std::filesystem::path& root, const ContentCacheKey& key, bool exclusive)
        : handle_{openCacheLock(root), CloseHandle}
    {
        const std::span bytes{key};
        range_.Offset = readU32(bytes.first<4>());
        range_.OffsetHigh = readU32(bytes.subspan<4, 4>()) & 0x7fff'ffff;
        const auto flags = exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0;
        if (LockFileEx(handle_.get(), flags, 0, 1, 0, &range_) == 0) {
            throw std::runtime_error{"Cannot lock Forge cache entry (Windows error " + std::to_string(GetLastError()) + ")"};
        }
    }

    ~CacheEntryLock()
    {
        UnlockFileEx(handle_.get(), 0, 1, 0, &range_);
    }

    CacheEntryLock(const CacheEntryLock&) = delete;
    CacheEntryLock& operator=(const CacheEntryLock&) = delete;

private:
    std::unique_ptr<void, decltype(&CloseHandle)> handle_;
    OVERLAPPED range_{};
};
#endif

std::optional<std::vector<CacheArtifact>> readEntry(const std::filesystem::path& path, const ContentCacheKey& key)
{
    const auto file = core::readBoundedFile(path, fixedEntryBytes, maxEntryBytes);
    if (!file) {
        return std::nullopt;
    }
    constexpr auto digestBytes = ContentCacheKey{}.size();
    const std::span<const std::byte> stored{*file};
    if (!std::ranges::equal(stored.first(magic.size()), bytesOf(magic)) ||
        !std::ranges::equal(stored.subspan(magic.size(), digestBytes), key)) {
        return std::nullopt;
    }
    const auto body = stored.first(stored.size() - digestBytes);
    blake3_hasher hash;
    blake3_hasher_init(&hash);
    hashBytes(hash, body);
    if (!std::ranges::equal(finishHash(hash), stored.last(digestBytes))) {
        return std::nullopt;
    }

    auto fields = body.subspan(magic.size() + digestBytes);
    const auto count = readU32(fields.first<sizeof(std::uint32_t)>());
    fields = fields.subspan(sizeof(std::uint32_t));
    if (count == 0 || count > maxArtifacts) {
        return std::nullopt;
    }
    std::vector<CacheArtifact> artifacts;
    artifacts.reserve(count);
    std::string_view previous;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (fields.size() < 2 * sizeof(std::uint32_t)) {
            return std::nullopt;
        }
        const auto nameSize = readU32(fields.first<sizeof(std::uint32_t)>());
        const auto dataSize = readU32(fields.subspan<sizeof(std::uint32_t), sizeof(std::uint32_t)>());
        fields = fields.subspan(2 * sizeof(std::uint32_t));
        if (nameSize > maxNameBytes || dataSize > maxArtifactBytes || nameSize > fields.size() ||
            dataSize > fields.size() - nameSize) {
            return std::nullopt;
        }
        const std::string_view name{reinterpret_cast<const char*>(fields.data()), nameSize};
        if (!validName(name) || name <= previous) {
            return std::nullopt;
        }
        const auto data = fields.subspan(nameSize, dataSize);
        artifacts.push_back({std::string{name}, {data.begin(), data.end()}});
        previous = name;
        fields = fields.subspan(static_cast<std::size_t>(nameSize) + dataSize);
    }
    if (!fields.empty()) {
        return std::nullopt;
    }
    return artifacts;
}

} // namespace

ContentCacheKey contentCacheKey(const CompileRecipe& recipe, std::span<const std::span<const std::byte>> inputs)
{
    if (recipe.importerVersion.empty() || recipe.compilerVersion.empty() || recipe.runtimeSchemaVersion.empty() ||
        recipe.target.empty() || inputs.empty()) {
        throw std::invalid_argument{"Incomplete Forge cache recipe or source list"};
    }

    blake3_hasher hash;
    blake3_hasher_init_derive_key(&hash, "KinetiK Forge content cache key v1");
    const auto part = [&hash](std::span<const std::byte> bytes) {
        hashBytes(hash, littleEndian(std::uint64_t{bytes.size()}));
        hashBytes(hash, bytes);
    };
    for (const auto field : {recipe.importerVersion, recipe.compilerVersion, recipe.runtimeSchemaVersion,
                             recipe.settings, recipe.target}) {
        part(bytesOf(field));
    }
    hashBytes(hash, littleEndian(std::uint64_t{inputs.size()}));
    for (const auto input : inputs) {
        part(input);
    }
    return finishHash(hash);
}

std::optional<std::vector<CacheArtifact>> loadCachedArtifacts(const std::filesystem::path& root,
                                                             const ContentCacheKey& key)
{
    const auto path = cachePath(root, key);
#ifdef _WIN32
    if (!std::filesystem::exists(root)) {
        return std::nullopt;
    }
    const CacheEntryLock lock{root, key, false};
#endif
    return readEntry(path, key);
}

bool storeCachedArtifacts(const std::filesystem::path& root, const ContentCacheKey& key,
                          std::span<const CacheArtifact> artifacts)
{
    if (artifacts.empty()) {
        throw std::invalid_argument{"Cannot cache an empty Forge artifact set"};
    }
    if (artifacts.size() > maxArtifacts) {
        return false;
    }
    std::size_t entrySize = fixedEntryBytes;
    std::string_view previous;
    for (const auto& [name, bytes] : artifacts) {
        if (!validName(name) || name <= previous) {
            throw std::invalid_argument{"Invalid or unsorted Forge cache artifact name"};
        }
        if (bytes.size() > maxArtifactBytes) {
            return false;
        }
        entrySize += 2 * sizeof(std::uint32_t) + name.size() + bytes.size();
        if (entrySize > maxEntryBytes) {
            return false;
        }
        previous = name;
    }

    std::filesystem::create_directories(root);
    const auto path = cachePath(root, key);
#ifdef _WIN32
    const CacheEntryLock lock{root, key, true};
#endif
    if (const auto existing = readEntry(path, key); existing && std::ranges::equal(*existing, artifacts)) {
        return true;
    }
    const PendingFile pending{path};
    std::ofstream output{pending.file(), std::ios::binary | std::ios::trunc};
    blake3_hasher hash;
    blake3_hasher_init(&hash);
    const auto write = [&output, &hash](std::span<const std::byte> bytes) {
        writeBytes(output, bytes);
        hashBytes(hash, bytes);
    };
    write(bytesOf(magic));
    write(key);
    write(littleEndian(static_cast<std::uint32_t>(artifacts.size())));
    for (const auto& [name, bytes] : artifacts) {
        write(littleEndian(static_cast<std::uint32_t>(name.size())));
        write(littleEndian(static_cast<std::uint32_t>(bytes.size())));
        write(bytesOf(name));
        write(bytes);
    }
    writeBytes(output, finishHash(hash));
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write complete Forge cache entry"};
    }

    pending.publish();
    return true;
}

} // namespace kinetik::forge
