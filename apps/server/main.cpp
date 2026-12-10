#include <kinetik/core/version.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) try
{
    std::cout << "KinetiK Dedicated Server " << kinetik::core::version() << std::endl;
    if (argc != 1) {
        if (argc != 3 || std::string_view{argv[1]} != "--collision") {
            std::cerr << "Usage: kinetik-game-server [--collision <map.kcol>]\n";
            return EXIT_FAILURE;
        }
        using namespace kinetik::serialization;
        const auto resource = readCollisionAsset(argv[2]);
        std::cout << "map=" << uuidString(resource.mapId) << " revision=" << revisionHex(resource.revision)
                  << " static_boxes=" << resource.boxes.size() << '\n';
    }
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
