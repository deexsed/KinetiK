#include <kinetik/forge/asset_registry.hpp>

#include "../pending_file.hpp"

#include <kinetik/core/file.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <bcrypt.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace kinetik::forge {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr std::wstring_view metadataSuffix = L".asset.meta";
constexpr std::size_t maxMetadataBytes = 4096;

std::string utf8(const fs::path& path)
{
    const auto bytes = path.generic_u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[noreturn]] void fail(std::string_view reason, const fs::path& path)
{
    throw std::runtime_error{std::string{reason} + ": " + utf8(path)};
}

bool hasMetadataSuffix(std::wstring_view name)
{
    return name.size() >= metadataSuffix.size() &&
           CompareStringOrdinal(name.data() + name.size() - metadataSuffix.size(),
                                static_cast<int>(metadataSuffix.size()), metadataSuffix.data(),
                                static_cast<int>(metadataSuffix.size()), TRUE) == CSTR_EQUAL;
}

std::optional<DWORD> attributes(const fs::path& path)
{
    const auto flags = GetFileAttributesW(path.c_str());
    if (flags != INVALID_FILE_ATTRIBUTES) {
        return flags;
    }
    const auto error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        return std::nullopt;
    }
    fail("Cannot read file attributes (Windows error " + std::to_string(error) + ")", path);
}

void requireDirectory(const fs::path& path)
{
    const auto flags = attributes(path);
    if (!flags || (*flags & FILE_ATTRIBUTE_DIRECTORY) == 0 || (*flags & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        fail("Expected a directory without a reparse point", path);
    }
}

void requireFile(DWORD flags, const fs::path& path)
{
    if ((flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0) {
        fail("Expected a regular file without a reparse point", path);
    }
}

fs::path actualFilename(const fs::path& path)
{
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW(path.c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) {
        fail("Cannot resolve the asset filename", path);
    }
    FindClose(search);
    return data.cFileName;
}

fs::path sourceFilename(const fs::path& root, const fs::path& relative)
{
    if (relative.empty() || relative.has_root_path() || hasMetadataSuffix(relative.filename().native())) {
        fail("Expected a source path relative to the asset root", relative);
    }
    auto current = root;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        const auto& name = part->native();
        if (name.empty() || name == L"." || name == L".." || name.ends_with(L'.') ||
            name.ends_with(L' ') || name.find_first_of(L":*?\"<>|") != std::wstring::npos ||
            name.contains(L'\0')) {
            fail("Invalid asset path component", relative);
        }
        current /= *part;
        if (std::next(part) != relative.end()) {
            requireDirectory(current);
        }
    }
    const auto flags = attributes(current);
    if (!flags) {
        fail("Missing asset source", current);
    }
    requireFile(*flags, current);
    return actualFilename(current);
}

std::optional<AssetUuid> readMetadata(const fs::path& path)
{
    const auto flags = attributes(path);
    if (!flags) {
        return std::nullopt;
    }
    requireFile(*flags, path);
    if (actualFilename(path) != path.filename()) {
        fail("Asset metadata filename must match the source followed by .asset.meta", path);
    }
    const auto bytes = core::readBoundedFile(path, 1, maxMetadataBytes);
    if (!bytes) {
        fail("Cannot read asset metadata or its size is outside 1–4096 bytes", path);
    }
    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    std::size_t fields = 0;
    const auto countKeys = [&fields](int, Json::parse_event_t event, Json&) {
        if (event == Json::parse_event_t::key) {
            ++fields;
        }
        return true;
    };
    const auto metadata = Json::parse(text, countKeys, false);
    if (text.contains('\0') || !metadata.is_object() || metadata.size() != 2 || fields != 2 ||
        !metadata.contains("schemaVersion") || !metadata["schemaVersion"].is_number_integer() ||
        metadata["schemaVersion"] != 1 || !metadata.contains("id") || !metadata["id"].is_string()) {
        fail("Invalid asset metadata (expected schemaVersion 1 and id)", path);
    }
    try {
        return AssetUuid{core::parseUuid(metadata["id"].get_ref<const std::string&>())};
    } catch (const std::runtime_error& error) {
        fail(error.what(), path);
    }
}

AssetUuid generateUuid()
{
    AssetUuid id{};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(id.value.data()),
                        static_cast<ULONG>(id.value.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        throw std::runtime_error{"Cannot generate an asset UUID"};
    }
    id.value[6] = (id.value[6] & std::byte{0x0f}) | std::byte{0x40};
    id.value[8] = (id.value[8] & std::byte{0x3f}) | std::byte{0x80};
    return id;
}

std::vector<fs::path> metadataFiles(const fs::path& root)
{
    std::vector<fs::path> paths;
    std::error_code error;
    auto entry = fs::recursive_directory_iterator{root, error};
    if (error) {
        fail("Cannot enumerate asset directory", root);
    }
    const fs::recursive_directory_iterator end;
    while (entry != end) {
        const auto& path = entry->path();
        const auto flags = attributes(path);
        if (!flags || (*flags & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            entry.disable_recursion_pending();
        }
        if (hasMetadataSuffix(path.filename().native())) {
            entry.disable_recursion_pending();
            paths.push_back(path.lexically_relative(root));
        }
        entry.increment(error);
        if (error) {
            fail("Cannot enumerate asset tree", root);
        }
    }
    std::ranges::sort(paths);
    return paths;
}

} // namespace

AssetRegistry AssetRegistry::scan(const fs::path& root)
{
    requireDirectory(root);
    AssetRegistry registry;
    for (const auto& relative : metadataFiles(root)) {
        auto name = relative.filename().native();
        if (!name.ends_with(metadataSuffix) || name.size() == metadataSuffix.size()) {
            fail("Invalid asset metadata filename", root / relative);
        }
        name.resize(name.size() - metadataSuffix.size());
        const auto source = relative.parent_path() / name;
        const auto id = readMetadata(root / relative);
        if (!id) {
            fail("Asset metadata disappeared during scan", root / relative);
        }
        if (sourceFilename(root, source) != source.filename()) {
            fail("Asset metadata filename must match the source followed by .asset.meta", root / relative);
        }
        registry.assets_.push_back({*id, source});
    }
    // Preserve path order for duplicate diagnostics.
    std::ranges::stable_sort(registry.assets_, {}, &AssetRecord::id);
    const auto duplicate = std::ranges::adjacent_find(registry.assets_, {}, &AssetRecord::id);
    if (duplicate != registry.assets_.end()) {
        throw std::runtime_error{"Duplicate asset UUID " + core::uuidString(duplicate->id.value) +
                                 ": " + utf8(duplicate->source) + " and " + utf8(std::next(duplicate)->source)};
    }
    return registry;
}

const AssetRecord* AssetRegistry::find(AssetUuid id) const noexcept
{
    const auto entry = std::ranges::lower_bound(assets_, id, {}, &AssetRecord::id);
    return entry != assets_.end() && entry->id == id ? &*entry : nullptr;
}

AssetUuid registerAsset(const fs::path& root, const fs::path& relativeSource)
{
    requireDirectory(root);
    auto metadata = root / relativeSource.parent_path() / sourceFilename(root, relativeSource);
    metadata += metadataSuffix;
    if (const auto id = readMetadata(metadata)) {
        return *id;
    }

    const auto id = generateUuid();
    const PendingFile output{metadata};
    output.write(Json{{"schemaVersion", 1}, {"id", core::uuidString(id.value)}}.dump(2) + '\n');
    if (MoveFileExW(output.file().c_str(), metadata.c_str(), 0) != 0) {
        return id;
    }
    const auto error = GetLastError();
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
        if (const auto published = readMetadata(metadata)) {
            return *published;
        }
    }
    fail("Cannot publish asset metadata (Windows error " + std::to_string(error) + ")", metadata);
}

} // namespace kinetik::forge
