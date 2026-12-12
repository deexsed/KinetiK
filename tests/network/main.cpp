#include "scenario.hpp"

#include <kinetik/physics/jolt_runtime.hpp>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

std::string asciiArgument(std::basic_string_view<std::filesystem::path::value_type> value)
{
    std::string result;
    result.reserve(value.size());
    for (const auto unit : value) {
        if (static_cast<unsigned>(unit) > 0x7Fu) {
            throw std::runtime_error{"Expected an ASCII mode and a numeric IP address with a port"};
        }
        result.push_back(static_cast<char>(unit));
    }
    return result;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    using namespace kinetik::network_test;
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
