#include <kinetik/core/uuid.hpp>
#include <kinetik/forge/asset_registry.hpp>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using kinetik::forge::AssetRegistry;
using kinetik::forge::AssetUuid;

AssetUuid parseAssetUuid(std::wstring_view argument)
{
    std::string text;
    text.reserve(argument.size());
    for (const wchar_t codePoint : argument) {
        if (codePoint > 0x7f) {
            throw std::runtime_error{"Asset UUID must use ASCII"};
        }
        text.push_back(static_cast<char>(codePoint));
    }
    return AssetUuid{kinetik::core::parseUuid(text)};
}

} // namespace

int wmain(int argc, wchar_t** argv) try
{
    const std::wstring_view command = argc > 1 ? argv[1] : L"";
    if (command == L"register" && argc == 4) {
        const auto id = kinetik::forge::registerAsset(argv[2], argv[3]);
        std::cout << kinetik::core::uuidString(id.value) << '\n';
    } else if (command == L"validate" && argc == 3) {
        const auto registry = AssetRegistry::scan(argv[2]);
        std::cout << "assets=" << registry.assets().size() << '\n';
    } else if (command == L"inspect" && argc == 4) {
        const auto id = parseAssetUuid(argv[3]);
        const auto registry = AssetRegistry::scan(argv[2]);
        const auto* asset = registry.find(id);
        if (asset == nullptr) {
            throw std::runtime_error{"Asset UUID not found: " + kinetik::core::uuidString(id.value)};
        }
        const auto path = asset->source.generic_u8string();
        std::cout << std::string_view{reinterpret_cast<const char*>(path.data()), path.size()} << '\n';
    } else {
        throw std::runtime_error{
            "Usage: assetc register <root> <relative-source> | validate <root> | inspect <root> <uuid>"};
    }
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << "Forge registry: " << error.what() << '\n';
    return EXIT_FAILURE;
}
