#include <kinetik/serialization/project.hpp>

#include <kinetik/core/file.hpp>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#endif

#include <algorithm>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

namespace kinetik::serialization {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr std::size_t maxProjectBytes = 4096;
constexpr unsigned projectVersion = 1;

Project layout(const fs::path& file, const core::Uuid& id)
{
    return {id, file, file.parent_path() / "assets", file.parent_path() / "maps"};
}

void requirePlain(const fs::path& path, fs::file_type type)
{
#ifdef _WIN32
    // Junctions and other reparse points may look like ordinary directories.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        throw std::runtime_error{"Missing project path or unsupported reparse point"};
    }
#endif
    if (fs::symlink_status(path).type() != type) {
        throw std::runtime_error{"Missing project path, link or incorrect entry type"};
    }
}

void requireParent(const fs::path& path)
{
    if (!path.is_absolute() || !path.has_filename()) {
        throw std::runtime_error{"Expected an absolute project path"};
    }
#ifdef _WIN32
    if (path.root_name().native().size() != 2) {
        throw std::runtime_error{"A project requires a local drive"};
    }
#endif
    auto current = path.root_path();
    for (const auto& part : path.relative_path()) {
        const auto name = part.u8string();
        if (name.empty() || name == u8"." || name == u8".." || name.ends_with(u8'.') || name.ends_with(u8' ') ||
            name.contains(u8'\0') || name.find_first_of(u8":*?\"<>|\\") != std::u8string::npos) {
            throw std::runtime_error{"Invalid project path component"};
        }
        current /= part;
        if (current != path) {
            requirePlain(current, fs::file_type::directory);
        }
    }
}

core::Uuid readProjectId(const fs::path& file)
{
    const auto bytes = core::readBoundedFile(file, 1, maxProjectBytes);
    if (!bytes || std::ranges::contains(*bytes, std::byte{0})) {
        throw std::runtime_error{"Cannot read a bounded project manifest without NUL bytes"};
    }
    const auto* first = reinterpret_cast<const char*>(bytes->data());
    unsigned keys = 0;
    const auto document = Json::parse(first, first + bytes->size(),
        [&](int depth, Json::parse_event_t event, Json&) {
            if (depth > 1 || (event == Json::parse_event_t::key && ++keys > 2)) {
                throw std::runtime_error{"Expected a flat project manifest with two unique fields"};
            }
            return true;
        }, false);
    if (!document.is_object() || !document.contains("schemaVersion") || !document.contains("projectId") ||
        !document.at("projectId").is_string()) {
        throw std::runtime_error{"Invalid UTF-8 JSON project manifest"};
    }
    const auto& version = document.at("schemaVersion");
    if (!version.is_number_unsigned() || version != projectVersion) {
        throw std::runtime_error{"Unsupported project schema version"};
    }
    return core::parseUuid(document.at("projectId").get_ref<const std::string&>());
}

// std::filesystem::rename may replace an existing empty directory on Linux.
void publishNewDirectory(const fs::path& staging, const fs::path& destination)
{
#ifdef _WIN32
    const bool published = MoveFileW(staging.c_str(), destination.c_str()) != 0;
#else
    const bool published = renameat2(AT_FDCWD, staging.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) == 0;
#endif
    if (!published) {
        throw std::runtime_error{"Cannot publish project. Choose a new directory in a writable location"};
    }
}

struct StagingDirectory {
    explicit StagingDirectory(fs::path staging) : path{std::move(staging)} {}
    StagingDirectory(const StagingDirectory&) = delete;
    StagingDirectory& operator=(const StagingDirectory&) = delete;

    fs::path path;
    ~StagingDirectory()
    {
        std::error_code ignored;
        if (!path.empty()) {
            fs::remove_all(path, ignored);
        }
    }
};

} // namespace

Project createProject(const fs::path& directory, const core::Uuid& id)
{
    if (id == core::Uuid{}) {
        throw std::runtime_error{"Project UUID must be nonzero"};
    }
    requireParent(directory);
    auto project = layout(directory / "project.kinproj", id);
    const auto text = Json{{"schemaVersion", projectVersion}, {"projectId", core::uuidString(id)}}.dump(2) + '\n';
    std::random_device random;
    auto path = directory.parent_path() / (".kinetik-" + std::to_string(random()) + "-" + std::to_string(random()));
    if (!fs::create_directory(path)) {
        throw std::runtime_error{"Cannot allocate a project staging directory"};
    }
    StagingDirectory staging{std::move(path)};
    const auto pending = layout(staging.path / project.file.filename(), id);
    if (!fs::create_directory(pending.assets) || !fs::create_directory(pending.maps)) {
        throw std::runtime_error{"Cannot create project content directories"};
    }
    std::ofstream output{pending.file, std::ios::binary | std::ios::noreplace};
    output << text;
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write project manifest"};
    }
    publishNewDirectory(staging.path, directory);
    staging.path.clear();
    return project;
}

Project loadProject(const fs::path& file)
{
    requireParent(file);
    if (file.extension() != ".kinproj") {
        throw std::runtime_error{"Expected a .kinproj file"};
    }
    requirePlain(file, fs::file_type::regular);
    if (fs::hard_link_count(file) != 1) {
        throw std::runtime_error{"Project manifest must not have hard links"};
    }
    auto project = layout(file, readProjectId(file));
    requirePlain(project.assets, fs::file_type::directory);
    requirePlain(project.maps, fs::file_type::directory);
    return project;
}

} // namespace kinetik::serialization
