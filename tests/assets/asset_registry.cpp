#include <kinetik/forge/asset_registry.hpp>

#include <barrier>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using kinetik::core::parseUuid;
using kinetik::forge::AssetRegistry;
using kinetik::forge::AssetUuid;
using kinetik::forge::registerAsset;

constexpr std::string_view lowId = "10000000-0000-4000-8000-000000000001";
constexpr std::string_view highId = "f0000000-0000-4000-8000-000000000001";

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

template <class Operation>
void expectRejection(Operation operation, std::string_view message)
{
    try {
        operation();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{std::string{message}};
}

class TestDirectory final {
public:
    TestDirectory()
    {
        const auto workingDirectory = fs::current_path();
        std::random_device random;
        for (unsigned attempt = 0; attempt < 8; ++attempt) {
            path_ = workingDirectory / fs::path{u8"Реестр ресурсов "};
            path_ += std::to_string(random());
            if (fs::create_directory(path_)) {
                return;
            }
        }
        throw std::runtime_error{"Cannot create asset registry test directory"};
    }

    ~TestDirectory()
    {
        std::error_code error;
        fs::remove_all(path_, error);
    }

    TestDirectory(const TestDirectory&) = delete;
    TestDirectory& operator=(const TestDirectory&) = delete;

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

fs::path sidecar(fs::path source)
{
    source += ".asset.meta";
    return source;
}

void write(const fs::path& path, std::string_view text)
{
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write asset registry test fixture");
}

std::string metadata(std::string_view id)
{
    return "{\"schemaVersion\":1,\"id\":\"" + std::string{id} + "\"}\n";
}

void checkRegistration(const fs::path& root)
{
    const fs::path source{u8"Фигура 🛰.gltf"};
    const fs::path untracked{u8"Черновик модели.gltf"};
    write(root / source, "source bytes");
    write(root / untracked, "untracked bytes");
    require(AssetRegistry::scan(root).assets().empty(), "Scan included an unregistered source");
    require(!fs::exists(sidecar(root / source)), "Scan created asset metadata");

    const auto id = registerAsset(root, source);
    require(id.value != kinetik::core::Uuid{}, "Registration returned a zero UUID");
    require(registerAsset(root, source) == id, "Repeated registration changed the UUID");
    const fs::path caseAlias{u8"фигура 🛰.GLTF"};
    if (fs::exists(root / caseAlias)) {
        require(registerAsset(root, caseAlias) == id, "Case alias created a different UUID");
    }
    const auto registry = AssetRegistry::scan(root);
    const auto* record = registry.find(id);
    require(registry.assets().size() == 1 && record && record->source == source,
            "Registry did not resolve the registered Unicode path");
    require(!registry.find(AssetUuid{}), "Registry resolved a missing UUID");

    const fs::path directory{u8"Перенесённые модели"};
    const auto moved = directory / fs::path{u8"Новое имя.gltf"};
    fs::create_directory(root / directory);
    fs::rename(root / source, root / moved);
    fs::rename(sidecar(root / source), sidecar(root / moved));
    const auto relocated = AssetRegistry::scan(root);
    record = relocated.find(id);
    require(relocated.assets().size() == 1 && record && record->source == moved,
            "Moving the source and metadata broke UUID resolution");
    require(registerAsset(root, moved) == id, "Registration after the move changed the UUID");
}

void checkInvalidAssets(const fs::path& root)
{
    const auto first = root / "a.gltf";
    const auto second = root / "z.gltf";
    write(first, "first source");
    write(second, "second source");
    write(sidecar(first), metadata(highId));
    write(sidecar(second), metadata(lowId));
    const auto registry = AssetRegistry::scan(root);
    const auto entries = registry.assets();
    require(entries.size() == 2 && entries[0].id.value == parseUuid(lowId) &&
                entries[1].id.value == parseUuid(highId), "Registry records are not sorted by UUID");

    write(sidecar(second), metadata(highId));
    const auto scan = [&] { static_cast<void>(AssetRegistry::scan(root)); };
    expectRejection(scan, "Registry accepted a duplicate asset UUID");

    for (const std::string_view invalid : {
             "{invalid JSON}",
             R"({"schemaVersion":2,"id":"10000000-0000-4000-8000-000000000001"})",
             R"({"schemaVersion":1.0,"id":"10000000-0000-4000-8000-000000000001"})",
             R"({"schemaVersion":1,"schemaVersion":1,"id":"10000000-0000-4000-8000-000000000001"})",
             R"({"schemaVersion":1,"id":"00000000-0000-0000-0000-000000000000"})",
             R"({"schemaVersion":1,"id":"F0000000-0000-4000-8000-000000000001"})",
             "{\"schemaVersion\":1,\"id\":\"\xff\"}",
         }) {
        write(sidecar(second), invalid);
        expectRejection(scan, "Registry accepted invalid asset metadata");
    }

    write(sidecar(second), metadata(lowId));
    auto wrongSuffix = second;
    wrongSuffix += ".ASSET.META";
    const auto intermediate = root / "metadata.tmp";
    fs::rename(sidecar(second), intermediate);
    fs::rename(intermediate, wrongSuffix);
    expectRejection(scan, "Registry accepted a noncanonical metadata suffix");
    if (fs::exists(sidecar(second))) {
        expectRejection([&] { static_cast<void>(registerAsset(root, second.filename())); },
                        "Registration accepted a noncanonical metadata suffix");
    }
    fs::rename(wrongSuffix, intermediate);
    fs::rename(intermediate, sidecar(second));
    fs::remove(second);
    expectRejection(scan, "Registry accepted orphan asset metadata");
}

void checkTraversal(const fs::path& root)
{
    const auto outside = root.parent_path() / "outside.gltf";
    write(outside, "outside source");
    expectRejection([&] { static_cast<void>(registerAsset(root, "../outside.gltf")); },
                    "Registration accepted a path outside the asset root");
    expectRejection([&] { static_cast<void>(registerAsset(root, outside)); },
                    "Registration accepted an absolute source path");
    require(!fs::exists(sidecar(outside)), "Registration created metadata outside the root");
}

void checkConcurrentRegistration(const fs::path& root)
{
    const fs::path source{u8"Общий файл.gltf"};
    write(root / source, "shared source");
    std::barrier<> start{2};
    auto worker = std::async(std::launch::async, [&] {
        start.arrive_and_wait();
        return registerAsset(root, source);
    });
    start.arrive_and_wait();
    const auto id = registerAsset(root, source);
    require(worker.get() == id, "Concurrent registration returned different UUIDs");

    const auto registry = AssetRegistry::scan(root);
    require(registry.assets().size() == 1 && registry.find(id),
            "Concurrent registration did not publish exactly one UUID");
    require(std::distance(fs::directory_iterator{root}, fs::directory_iterator{}) == 2,
            "Concurrent registration left staging files behind");
}

} // namespace

int main() try
{
    const TestDirectory directory;
    const auto root = directory.path() / fs::path{u8"Исходные ресурсы"};
    for (const auto* name : {"registration", "invalid", "traversal", "concurrent"}) {
        fs::create_directories(root / name);
    }
    checkRegistration(root / "registration");
    checkInvalidAssets(root / "invalid");
    checkTraversal(root / "traversal");
    checkConcurrentRegistration(root / "concurrent");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
