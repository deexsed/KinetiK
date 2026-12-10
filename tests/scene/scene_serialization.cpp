#include <kinetik/serialization/scene.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using kinetik::core::parseUuid;
using kinetik::serialization::loadScene;
using kinetik::serialization::saveScene;
using kinetik::world::LocalTransform;
using kinetik::world::World;

constexpr std::string_view sceneId = "01234567-89ab-cdef-1234-567890abcdef";
constexpr std::string_view parentId = "90000000-0000-0000-0000-000000000001";
constexpr std::string_view childId = "10000000-0000-0000-0000-000000000001";
constexpr std::string_view emptyId = "20000000-0000-0000-0000-000000000001";

constexpr std::string_view validJson = R"({
 "schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef","entities":[
 {"id":"10000000-0000-0000-0000-000000000001","components":[
 {"type":"kinetik.transform","version":1,"position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1],
 "parent":"90000000-0000-0000-0000-000000000001"}]},
 {"id":"90000000-0000-0000-0000-000000000001","components":[
 {"type":"kinetik.transform","version":1,"position":[1,0,0],"rotation":[0,0,0,1],"scale":[1,1,1],
 "parent":null}]}]})";

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

void write(const std::filesystem::path& path, std::string_view text)
{
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    require(static_cast<bool>(file), "Cannot write scene fixture");
}

std::string replace(std::string_view text, std::string_view key, std::string_view value)
{
    const auto position = text.find(key);
    require(position != std::string_view::npos, "Cannot construct scene fixture");
    return std::string{text}.replace(position, key.size(), value);
}

void expectRejected(const std::filesystem::path& path, std::string_view text, std::string_view reason)
{
    write(path, text);
    try {
        static_cast<void>(loadScene(path));
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(reason), error.what());
        return;
    }
    throw std::runtime_error{"Scene accepted invalid data expected to fail with: " + std::string{reason}};
}

void roundtrip(const std::filesystem::path& path)
{
    const auto id = parseUuid(sceneId);
    const auto rootUuid = parseUuid(parentId);
    const auto childUuid = parseUuid(childId);
    const auto emptyUuid = parseUuid(emptyId);
    World source;
    const auto root = source.create(rootUuid).value();
    static_cast<void>(source.create(emptyUuid).value());
    const auto child = source.create(childUuid).value();

    const LocalTransform rootTransform{{1.0f, 2.0f, -3.5f}, {0.0f, 0.0f, 1.0f, 0.0f}, {2.0f, 3.0f, 4.0f}};
    const LocalTransform childTransform{{-12.25f, 0.0f, 71.5f}, {0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    source.setLocalTransform(root, rootTransform).value();
    source.setLocalTransform(child, childTransform).value();
    source.setParent(child, root).value();

    std::ostringstream output;
    saveScene(output, id, source);
    const auto text = output.str();
    require(text.find("\"id\": \"" + std::string{childId}) < text.find("\"id\": \"" + std::string{emptyId}) &&
                text.find("\"id\": \"" + std::string{emptyId}) < text.find("\"id\": \"" + std::string{parentId}),
            "Scene entity records are not sorted by UUID");
    write(path, text);
    const auto loaded = loadScene(path);
    const auto loadedChild = loaded.world->find(childUuid).value();
    const auto loadedRoot = loaded.world->find(rootUuid).value();
    const auto loadedEmpty = loaded.world->find(emptyUuid).value();
    require(loaded.id == id && !loaded.world->isAlive(child), "Scene load lost identity or accepted a foreign handle");
    require(loaded.world->localTransform(loadedChild).value() == childTransform &&
                loaded.world->localTransform(loadedRoot).value() == rootTransform &&
                !loaded.world->localTransform(loadedEmpty).value(),
            "Scene load changed the local transforms");
    require(loaded.world->parent(loadedChild).value() == loadedRoot && !loaded.world->parent(loadedRoot).value(),
            "Scene load failed to remap parents by UUID");

    std::ostringstream savedAgain;
    saveScene(savedAgain, loaded.id, *loaded.world);
    require(savedAgain.str() == text, "Scene serialization was not canonical after roundtrip");
}

void rejectsInvalidInput(const std::filesystem::path& path)
{
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":1,\"schemaVersion\":1"),
                   "Duplicate key");
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":2"), "schema version");
    expectRejected(path, replace(validJson, "\"schemaVersion\":1", "\"schemaVersion\":1,\"extra\":null"), "Invalid fields");
    expectRejected(path, replace(validJson, sceneId, "00000000-0000-0000-0000-000000000000"), "UUID must be nonzero");
    expectRejected(path, replace(validJson, "\"id\":\"90000000-0000-0000-0000-000000000001\"",
                                 "\"id\":\"10000000-0000-0000-0000-000000000001\""), "Duplicate scene entity UUID");
    expectRejected(path, replace(validJson, "\"type\":\"kinetik.transform\"", "\"type\":\"unknown\""), "Unknown scene component");
    expectRejected(path, replace(validJson, "\"version\":1", "\"version\":2"), "component version");
    expectRejected(path, replace(validJson, "\"parent\":null}]", "\"parent\":null},{}]"), "duplicate scene component");
    expectRejected(path, replace(validJson, "\"position\":[0,0,0]", "\"position\":[0,0]"), "vector length");
    expectRejected(path, replace(validJson, "\"position\":[0,0,0]", "\"position\":[1e40,0,0]"), "float range");
    expectRejected(path, replace(validJson, "\"rotation\":[0,0,0,1]", "\"rotation\":[0,0,0,2]"), "Invalid scene local transform");
    expectRejected(path, replace(validJson, "\"parent\":\"90000000-0000-0000-0000-000000000001\"",
                                 "\"parent\":\"90000000-0000-0000-0000-000000000002\""), "unknown parent UUID");
    expectRejected(path, replace(validJson, "\"parent\":null", "\"parent\":\"10000000-0000-0000-0000-000000000001\""),
                   "parent cycle");
    expectRejected(path, replace(validJson, "kinetik.transform", std::string(1, static_cast<char>(0xff))), "Invalid UTF-8 JSON");
    expectRejected(path, std::string{validJson} + '\0', "NUL byte");
    expectRejected(path, std::string(24, '[') + "0" + std::string(24, ']'), "depth limit");
    expectRejected(path, std::string(kinetik::serialization::maxSceneBytes + 1, ' '), "size is outside the limit");

    std::string tooManyEntities = R"({"schemaVersion":1,"sceneId":"01234567-89ab-cdef-1234-567890abcdef","entities":[{})";
    for (std::size_t i = 0; i < kinetik::serialization::maxSceneEntities; ++i) {
        tooManyEntities += ",{}";
    }
    tooManyEntities += "]}";
    expectRejected(path, tooManyEntities, "entity limit");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected the scene fixture directory");
    const auto directory = std::filesystem::path{argv[1]} / std::filesystem::path{u8"Сцена 地図 🧪"};
    std::filesystem::create_directories(directory);
    roundtrip(directory / std::filesystem::path{u8"Проверка мира.json"});
    rejectsInvalidInput(directory / "invalid.json");
    std::cout << "Scene roundtrip, Unicode paths and input validation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
