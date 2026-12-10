#include <kinetik/core/file.hpp>
#include <kinetik/rendering/visual_material.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

using kinetik::rendering::VisualMaterial;
using Json = nlohmann::json;

VisualMaterial importMaterial(const std::filesystem::path& path)
{
    const auto bytes = kinetik::core::readBoundedFile(path, 1, 4096);
    if (!bytes) {
        throw std::runtime_error{"Cannot read a source visual material within the size limit"};
    }
    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    std::size_t fields{};
    const auto countKeys = [&fields](int, Json::parse_event_t event, Json&) {
        if (event == Json::parse_event_t::key) {
            ++fields;
        }
        return true;
    };
    if (text.contains('\0')) {
        throw std::runtime_error{"Invalid UTF-8 JSON in visual material"};
    }
    const auto source = Json::parse(text, countKeys, false);
    if (source.is_discarded()) {
        throw std::runtime_error{"Invalid UTF-8 JSON in visual material"};
    }
    if (!source.is_object() || source.size() != 2 || fields != source.size() ||
        !source.contains("baseColorLinear") || !source.contains("albedoTexture")) {
        throw std::runtime_error{"Visual material requires exactly baseColorLinear and albedoTexture"};
    }
    const auto& color = source.at("baseColorLinear");
    const auto& texture = source.at("albedoTexture");
    VisualMaterial value{};
    if (!color.is_array() || color.size() != value.baseColorLinear.size() || !texture.is_string()) {
        throw std::runtime_error{"Expected an RGBA array and a string albedoTexture in visual material"};
    }
    for (std::size_t i = 0; i < value.baseColorLinear.size(); ++i) {
        if (!color[i].is_number()) {
            throw std::runtime_error{"Expected a number in material baseColorLinear"};
        }
        // Check the original double before it is rounded to the runtime float range.
        const auto component = color[i].get<double>();
        if (!std::isfinite(component) || component < 0.0 || component > 1.0) {
            throw std::runtime_error{"Material baseColorLinear components must be finite and within [0, 1]"};
        }
        value.baseColorLinear[i] = static_cast<float>(component);
    }
    value.albedoTexture = texture.get<std::string>();
    return value;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc != 3) {
        throw std::runtime_error{"Usage: kinetik-forge-material <material.json> <material.kmat> or --texture-reference <material.kmat>"};
    }
    const std::filesystem::path destination{argv[2]};
    if (std::filesystem::path{argv[1]} == "--texture-reference") {
        const auto material = kinetik::rendering::readVisualMaterial(destination);
        static_cast<void>(kinetik::rendering::resolveMaterialAlbedo(destination.parent_path(), material));
        std::cout << material.albedoTexture << '\n';
        return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    const auto material = importMaterial(std::filesystem::path{argv[1]});
    static_cast<void>(kinetik::rendering::resolveMaterialAlbedo(destination.parent_path(), material));
    std::ostringstream compiled;
    kinetik::rendering::writeVisualMaterial(compiled, material);
    const auto bytes = compiled.view();
    std::ofstream output{destination, std::ios::binary | std::ios::trunc};
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write the compiled visual material"};
    }
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
