#include "scenario.hpp"

#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/physics/jolt_runtime.hpp>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    using namespace kinetik::network_test;
    using kinetik::network::asciiArgument;
    try {
        if (argc != 4) {
            std::cerr << "Usage: kinetik-network-spike server|driver|observer collision.kcol numeric-IP:port\n";
            return EXIT_FAILURE;
        }
        const auto mode = asciiArgument(argv[1]);
        if (mode != "server" && mode != "driver" && mode != "observer") {
            throw std::runtime_error("expected server, driver or observer");
        }
        const auto endpoint = asciiArgument(argv[3]);
        const kinetik::physics::JoltRuntime jolt;
        const auto asset = kinetik::serialization::readCollisionAsset(std::filesystem::path{argv[2]});
        const ServerOptions options{asset, findBarrier(asset), endpoint.c_str()};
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
