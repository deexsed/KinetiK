#include <kinetik/core/log.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/core/version.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <cstdlib>
#include <exception>
#include <format>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) try
{
    using namespace kinetik::core;
    if (!writeLog(*stdout, LogLevel::info, std::format("KinetiK Dedicated Server {}", version()))) {
        return EXIT_FAILURE;
    }
    if (argc != 1) {
        if (argc != 3 || std::string_view{argv[1]} != "--collision") {
            static_cast<void>(writeLog(*stderr, LogLevel::error, "Usage: kinetik-game-server [--collision <map.kcol>]"));
            return EXIT_FAILURE;
        }
        using namespace kinetik::serialization;
        const auto resource = readCollisionAsset(argv[2]);
        std::cout << "map=" << kinetik::core::uuidString(resource.mapId) << " revision=" << revisionHex(resource.revision)
                  << " static_boxes=" << resource.boxes.size() << '\n';
    }
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    static_cast<void>(kinetik::core::writeLog(*stderr, kinetik::core::LogLevel::error, error.what()));
    return EXIT_FAILURE;
}
