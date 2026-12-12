#include <kinetik/rendering/surface_material.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

int main() try
{
    using namespace kinetik;
    using world::SurfaceFinish;
    for (const auto finish : world::surfaceFinishes) {
        const auto rgb = rendering::surfaceColorSrgb(finish);
        const auto material = rendering::surfaceMaterial(finish);
        if (!serialization::validMeshMaterialFactors(material) || material.baseColor[3] != 1.0f ||
            std::ranges::any_of(material.textures, [](const auto& slot) { return slot.has_value(); }) ||
            material.emissive != std::array{0.0f, 0.0f, 0.0f}) {
            throw std::runtime_error{"Surface finish must be opaque, untextured and non-emissive"};
        }
        for (std::size_t i = 0; i < rgb.size(); ++i) {
            const auto linear = material.baseColor[i];
            const auto srgb = linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
            if (std::lround(srgb * 255) != rgb[i]) {
                throw std::runtime_error{"Linear base color does not match the editor swatch"};
            }
        }
    }
    const auto chalk = rendering::surfaceMaterial(SurfaceFinish::chalk);
    const auto clay = rendering::surfaceMaterial(SurfaceFinish::clay);
    const auto graphite = rendering::surfaceMaterial(SurfaceFinish::graphite);
    if (chalk.baseColor == clay.baseColor || chalk.baseColor == graphite.baseColor ||
        clay.baseColor == graphite.baseColor || graphite.roughness >= clay.roughness) {
        throw std::runtime_error{"Surface finishes lost their distinct appearance"};
    }
    try {
        static_cast<void>(rendering::surfaceMaterial(static_cast<SurfaceFinish>(-1)));
        throw std::runtime_error{"Invalid surface finish was accepted"};
    } catch (const std::invalid_argument&) {
        return EXIT_SUCCESS;
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
