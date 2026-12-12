#include <kinetik/serialization/project.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using kinetik::serialization::createProject;
using kinetik::serialization::loadProject;

const auto first = kinetik::core::parseUuid("10000000-0000-4000-8000-000000000001");
const auto second = kinetik::core::parseUuid("10000000-0000-4000-8000-000000000002");

void require(bool value, const char* diagnostic)
{
    if (!value) {
        throw std::runtime_error{diagnostic};
    }
}

void rejects(auto operation)
{
    try {
        static_cast<void>(operation());
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"Unexpectedly accepted an invalid project operation"};
}

struct Workspace {
    explicit Workspace(const fs::path& base) : root{base / std::to_string(std::random_device{}())}
    {
        fs::create_directories(base);
        require(fs::create_directory(root), "Cannot allocate unique project test directory");
    }
    ~Workspace()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    fs::path root;
};

void roundTrip(const fs::path& root)
{
    const auto directory = root / fs::path{u8"Первая карта 地図"};
    rejects([&] { return createProject(directory, {}); });
    rejects([&] { return createProject("relative", first); });
    rejects([&] { return createProject(root / ".." / root.filename() / directory.filename(), first); });
    require(fs::is_empty(root), "Rejected project creation left files");
    const auto created = createProject(directory, first);
    require(created.id == first && created.file == directory / "project.kinproj" &&
                created.assets == directory / "assets" && created.maps == directory / "maps" &&
                fs::is_regular_file(created.file) && fs::is_empty(created.assets) && fs::is_empty(created.maps),
            "Creation did not publish the full project layout");
    rejects([&] { return createProject(directory, second); });
    require(loadProject(created.file).id == first, "Duplicate creation overwrote an existing project");
    rejects([&] { return createProject(created.maps, second); });
    require(fs::is_empty(created.maps), "Creation replaced an existing empty directory");
    const auto moved = root / fs::path{u8"Вторая карта"};
    fs::rename(directory, moved);
    const auto opened = loadProject(moved / created.file.filename());
    require(opened.id == first && opened.assets == moved / "assets" && opened.maps == moved / "maps",
            "Relocating a project changed identity or retained obsolete paths");
    rejects([&] { return loadProject(opened.assets / ".." / opened.file.filename()); });
    const auto alias = root / "alias.kinproj";
    fs::create_hard_link(opened.file, alias);
    rejects([&] { return loadProject(opened.file); });
    fs::remove(alias);
    fs::remove(opened.maps);
    rejects([&] { return loadProject(opened.file); });
    require(!fs::exists(opened.maps), "Loading repaired an incomplete project without consent");
#ifndef _WIN32
    fs::create_directory_symlink(root, opened.maps);
    rejects([&] { return loadProject(opened.file); });
    rejects([&] { return createProject(opened.maps / "escape", second); });
    require(!fs::exists(root / "escape"), "Creation followed a symlink outside the selected root");
#endif
}

void invalidManifests(const fs::path& root)
{
    const auto project = createProject(root / "invalid", first);
    const auto invalid = [&](std::string_view text) {
        std::ofstream output{project.file, std::ios::binary | std::ios::trunc};
        output << text;
        output.close();
        require(static_cast<bool>(output), "Cannot prepare invalid project fixture");
        rejects([&] { return loadProject(project.file); });
    };
    const std::string prefix = R"({"schemaVersion":1,"projectId":"10000000-0000-4000-8000-000000000001")";
    invalid("");
    invalid(std::string(4097, ' '));
    invalid(prefix + "}" + '\0');
    invalid(prefix + R"(,"assets":"../outside"})");
    invalid(prefix + R"(,"schemaVersion":1})");
    invalid(R"({"schemaVersion":2,"projectId":"10000000-0000-4000-8000-000000000001"})");
    invalid(R"({"schemaVersion":1,"projectId":"00000000-0000-0000-0000-000000000000"})");
    invalid(R"({"schemaVersion":1,"projectId":{}})");
    invalid(std::string(100, '[') + "0" + std::string(100, ']'));
    invalid(std::string{"{\"projectId\":\""} + static_cast<char>(0xff) + "\",\"schemaVersion\":1}");
}

void concurrentCreation(const fs::path& root)
{
    const auto directory = root / "race";
    const auto create = [&](const auto& id) {
        try {
            static_cast<void>(createProject(directory, id));
            return true;
        } catch (const std::runtime_error&) {
            return false;
        }
    };
    auto attempt = std::async(std::launch::async, create, first);
    const bool secondWon = create(second);
    require(attempt.get() != secondWon && loadProject(directory / "project.kinproj").id == (secondWon ? second : first),
            "Concurrent creation published zero or multiple projects");
    for (const auto& entry : fs::directory_iterator(root)) {
        require(!entry.path().filename().u8string().starts_with(u8".kinetik-"), "Staging directory leaked");
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected the project fixture directory");
    const Workspace workspace{argv[1]};
    roundTrip(workspace.root);
    invalidManifests(workspace.root);
    concurrentCreation(workspace.root);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
