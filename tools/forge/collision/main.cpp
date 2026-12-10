#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::json;
using kinetik::core::parseUuid;
using kinetik::core::Uuid;
using kinetik::core::uuidString;
using kinetik::serialization::encodeCollisionAsset;
using kinetik::serialization::maxCollisionBoxes;
using kinetik::serialization::revisionHex;
using kinetik::serialization::StaticBox;
using kinetik::serialization::validateStaticBox;

constexpr std::streamoff maxSourceBytes = 2 * 1024 * 1024;

struct SourceMap {
    Uuid id;
    std::vector<StaticBox> boxes;

    bool operator==(const SourceMap&) const = default;
};

void validateFields(const Json& object, std::initializer_list<std::string_view> keys)
{
    if (!object.is_object() || object.size() != keys.size()) {
        throw std::runtime_error{"Unexpected map or box fields"};
    }
    for (const auto key : keys) {
        if (!object.contains(key)) {
            throw std::runtime_error{"Missing required map field: " + std::string{key}};
        }
    }
}

template <std::size_t Size>
std::array<float, Size> readComponents(const Json& values)
{
    if (!values.is_array() || values.size() != Size) {
        throw std::runtime_error{"Invalid number of vector components"};
    }
    std::array<float, Size> result{};
    for (std::size_t index = 0; index < Size; ++index) {
        const auto& item = values[index];
        if (!item.is_number()) {
            throw std::runtime_error{"Vector component must be a number"};
        }
        const auto value = item.get<double>();
        if (!(std::abs(value) <= 100'000.0)) {
            throw std::runtime_error{"Vector component out of bounds"};
        }
        result[index] = static_cast<float>(value);
    }
    return result;
}

SourceMap readMap(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary | std::ios::ate};
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > maxSourceBytes) {
        throw std::runtime_error{"Cannot open source map, or file size is invalid"};
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!input.seekg(0) || !input.read(text.data(), size) || input.peek() != std::char_traits<char>::eof() || input.bad()) {
        throw std::runtime_error{"Cannot read complete source map"};
    }
    if (text.contains('\0')) {
        throw std::runtime_error{"Source map contains a NUL byte"};
    }

    std::vector<std::set<std::string>> objectKeys;
    const auto document = Json::parse(text, [&](int depth, Json::parse_event_t event, Json& token) {
        if (depth > 5) {
            throw std::runtime_error{"Source map is nested too deeply"};
        }
        switch (event) {
            case Json::parse_event_t::object_start:
                objectKeys.emplace_back();
                break;
            case Json::parse_event_t::object_end:
                objectKeys.pop_back();
                break;
            case Json::parse_event_t::key:
                if (!objectKeys.back().insert(token.get<std::string>()).second) {
                    throw std::runtime_error{"Duplicate source map key"};
                }
                break;
            default:
                break;
        }
        return true;
    });
    validateFields(document, {"schemaVersion", "mapId", "boxes"});
    if (!document.at("schemaVersion").is_number_unsigned() || document.at("schemaVersion") != 1) {
        throw std::runtime_error{"Unsupported source map schema version"};
    }
    SourceMap source{parseUuid(document.at("mapId").get<std::string>()), {}};
    const auto& boxes = document.at("boxes");
    if (!boxes.is_array() || boxes.empty() || boxes.size() > maxCollisionBoxes) {
        throw std::runtime_error{"Invalid static box count"};
    }
    source.boxes.reserve(boxes.size());
    std::set<Uuid> ids;
    for (const auto& box : boxes) {
        validateFields(box, {"id", "center", "halfExtents", "rotation"});
        StaticBox parsed{parseUuid(box.at("id").get<std::string>()),
                         readComponents<3>(box.at("center")), readComponents<3>(box.at("halfExtents")),
                         readComponents<4>(box.at("rotation"))};
        validateStaticBox(parsed);
        if (!ids.insert(parsed.id).second) {
            throw std::runtime_error{"Duplicate static box UUID"};
        }
        source.boxes.push_back(parsed);
    }
    return source;
}

std::string serialize(const SourceMap& source)
{
    auto boxes = Json::array();
    for (const auto& box : source.boxes) {
        boxes.push_back({{"id", uuidString(box.id)}, {"center", box.center},
                         {"halfExtents", box.halfExtents}, {"rotation", box.rotation}});
    }
    return Json{{"schemaVersion", 1}, {"mapId", uuidString(source.id)}, {"boxes", std::move(boxes)}}.dump(2) + '\n';
}

// Publish only after the stream is closed and all validation has succeeded.
class PendingFile final {
public:
    explicit PendingFile(const std::filesystem::path& path) : destination_{path}
    {
        std::random_device random;
        for (unsigned attempt = 0; attempt < 8; ++attempt) {
            directory_ = path.parent_path() / (".forge-" + std::to_string(random()) + "-" + std::to_string(random()));
            staging_ = directory_ / "output";
            if (std::filesystem::create_directory(directory_)) {
                return;
            }
        }
        throw std::runtime_error{"Cannot allocate a temporary output directory"};
    }

    ~PendingFile()
    {
        std::error_code error;
        std::filesystem::remove(staging_, error);
        std::filesystem::remove(directory_, error);
    }
    PendingFile(const PendingFile&) = delete;
    PendingFile& operator=(const PendingFile&) = delete;

    [[nodiscard]] const std::filesystem::path& file() const { return staging_; }

    void write(std::string_view bytes) const
    {
        std::ofstream output{file(), std::ios::binary | std::ios::trunc};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            throw std::runtime_error{"Cannot write complete Forge output"};
        }
    }

    void publish() const { std::filesystem::rename(file(), destination_); }

private:
    std::filesystem::path destination_;
    std::filesystem::path directory_;
    std::filesystem::path staging_;
};

} // namespace

int wmain(int argc, wchar_t* argv[])
{
    try {
        if (argc != 4) {
            throw std::runtime_error{"Usage: kinetik-forge-collision <compile|roundtrip> <map.json> <output>"};
        }
        const std::wstring_view operation{argv[1]};
        if (operation != L"compile" && operation != L"roundtrip") {
            throw std::runtime_error{"Expected compile or roundtrip"};
        }
        const std::filesystem::path sourcePath{argv[2]};
        const std::filesystem::path outputPath{argv[3]};
        std::error_code equivalenceError;
        if (operation == L"compile" && std::filesystem::equivalent(sourcePath, outputPath, equivalenceError)) {
            throw std::runtime_error{"Source map and compiled output must be different files"};
        }
        const auto source = readMap(sourcePath);
        const PendingFile output{outputPath};
        if (operation == L"roundtrip") {
            output.write(serialize(source));
            if (readMap(output.file()) != source) {
                throw std::runtime_error{"Source map roundtrip changed its typed data"};
            }
            output.publish();
            std::cout << "roundtrip map=" << uuidString(source.id) << " boxes=" << source.boxes.size() << '\n';
        } else {
            const auto collision = encodeCollisionAsset(source.id, source.boxes);
            output.write({reinterpret_cast<const char*>(collision.bytes.data()), collision.bytes.size()});
            output.publish();
            std::cout << "revision=" << revisionHex(collision.revision) << '\n';
        }
        return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
    } catch (const std::exception& error) {
        std::cerr << "Forge collision: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
