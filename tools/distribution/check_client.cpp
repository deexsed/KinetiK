#include "internal.hpp"
#include "metadata.hpp"

#include <kinetik/serialization/kpak.hpp>
#include <kinetik/serialization/strict_json.hpp>
#include <session_limits.hpp>

#include <algorithm>
#include <iostream>

namespace {
using namespace kinetik;
using namespace kinetik::distribution;

void checkArena(const fs::path& directory)
{
    const auto bytes = readSmall(directory / "map.json", 4096);
    const auto metadata = serialization::detail::parseDocument(std::as_bytes(std::span{bytes}), "map.json");
    serialization::detail::requireFields(metadata,
        {"id", "name", "mapId", "revision", "players", "segments", "partsSha256"}, "map.json");
    const auto& name = metadata.at("name").get_ref<const std::string&>();
    require(!name.empty() && name.size() <= 2048 && !name.contains('\0'), "Invalid lobby map name");
    const auto archive = directory / "windows-client.kpak";
    checkFile(archive);
    const serialization::MapSource source{archive, serialization::MapTarget::client};
    const auto& map = source.manifest();
    require(metadata.at("id") == directory.filename().string() &&
            metadata.at("mapId") == core::uuidString(map.mapId) &&
            metadata.at("revision") == serialization::revisionHex(map.revision),
            "Map identity or revision mismatch");
    const auto players = std::ranges::count(map.bodies, world::MotionType::dynamic, &serialization::MapBody::motion);
    const auto segments = std::ranges::count_if(map.bodies, [](const auto& body) { return body.segment.has_value(); });
    require(players >= 2 && players <= static_cast<std::ptrdiff_t>(contracts::maxSeats) &&
            metadata.at("players").is_number_unsigned() && metadata.at("players") == players &&
            metadata.at("segments").is_number_unsigned() && metadata.at("segments") == segments,
            "Map roster or segment count mismatch");
    const auto parts = directory / "vehicle-parts.txt";
    checkFile(parts);
    const auto size = fs::file_size(parts);
    require(size && size <= 128 * 1024 &&
            matches(parts, File{metadata.at("partsSha256").get<std::string>(), size, "vehicle-parts.txt"}),
            "Vehicle bindings do not match the map");
    (void)source.collision();
    auto remaining = serialization::maxMapClientResourceBytes;
    for (std::size_t i = 0; i < map.meshes.size(); ++i) remaining -= source.mesh(i, remaining).size();
    for (std::size_t i = 0; i < map.textures.size(); ++i) remaining -= source.texture(i, remaining).size();
}
} // namespace

int wmain(int argc, wchar_t** argv) try
{
    if (argc != 2) throw std::invalid_argument{"Expected staged game directory"};
    const kinetik::https::CurlRuntime runtime;
    (void)kinetik::client::readServiceOrigin(argv[1]);
    for (const auto path : kinetik::distribution::inventory()) {
        if (path.ends_with("/map.json")) checkArena((std::filesystem::path{argv[1]} / path).parent_path());
    }
    std::cout << static_cast<unsigned>(kinetik::contracts::protocolVersion) << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
