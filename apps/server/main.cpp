#include <kinetik/core/log.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/core/version.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) try
{
    using namespace kinetik::core;
    if (!writeLog(*stdout, LogLevel::info, std::format("KinetiK Dedicated Server {}", version()))) {
        return EXIT_FAILURE;
    }
    if (argc != 1) {
        if (argc != 3) {
            static_cast<void>(writeLog(*stderr, LogLevel::error,
                "Usage: kinetik-game-server [--map <linux-server directory> | --collision <map.kcol>]"));
            return EXIT_FAILURE;
        }
        using namespace kinetik::serialization;
        const auto option = std::string_view{argv[1]};
        if (option == "--map") {
            const std::filesystem::path path{argv[2]};
            const auto map = readMapPackage(path / "manifest.kmap");
            if (map.target != MapTarget::server) {
                throw std::runtime_error{"Expected a server map package"};
            }
            const auto collision = readCollisionAsset(path / "collision.kcol");
            if (collision.mapId != map.mapId || !map.collisionRevision ||
                collision.revision != *map.collisionRevision) {
                throw std::runtime_error{"Map collision identity or revision does not match the manifest"};
            }
            for (const auto& box : collision.boxes) {
                if (!std::ranges::binary_search(map.entityIds, box.id)) {
                    throw std::runtime_error{"Map collision references an unknown entity"};
                }
            }
            std::cout << "map=" << uuidString(map.mapId) << " revision=" << revisionHex(map.revision)
                      << " objects=" << map.entityIds.size() << " static_boxes=" << collision.boxes.size() << '\n';
            for (const auto& id : map.entityIds) {
                std::cout << "entity=" << uuidString(id) << '\n';
            }
        } else if (option == "--collision") {
            const auto resource = readCollisionAsset(argv[2]);
            std::cout << "map=" << uuidString(resource.mapId) << " revision=" << revisionHex(resource.revision)
                      << " static_boxes=" << resource.boxes.size() << '\n';
        } else {
            throw std::runtime_error{"Unknown server command"};
        }
    }
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    static_cast<void>(kinetik::core::writeLog(*stderr, kinetik::core::LogLevel::error, error.what()));
    return EXIT_FAILURE;
}
