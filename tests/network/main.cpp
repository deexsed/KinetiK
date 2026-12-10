#include "scenario.hpp"

#include "../physics/fixture/jolt_runtime.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string_view>

int main(int argc, char** argv)
{
    using namespace kinetik::network_test;
    try {
        if (argc != 4) {
            std::cerr << "Usage: kinetik-network-spike server|driver|observer collision.kcol numeric-IP:port\n";
            return EXIT_FAILURE;
        }
        const std::string_view mode{argv[1]};
        if (mode != "server" && mode != "driver" && mode != "observer") {
            throw std::runtime_error("expected server, driver or observer");
        }
        const kinetik::test::JoltRuntime jolt;
        const auto asset = kinetik::serialization::readCollisionAsset(std::filesystem::path{argv[2]});
        const ServerOptions options{asset, findBarrier(asset), argv[3]};
        std::cout << "revision=" << kinetik::serialization::revisionHex(asset.revision)
                  << " mode=" << mode << " endpoint=" << options.endpoint << std::endl;
        if (mode == "server") {
            return runServer(options);
        }
        return runClient(options, mode == "driver" ? Role::driver : Role::observer);
    } catch (const std::exception& error) {
        std::cerr << "network spike: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
