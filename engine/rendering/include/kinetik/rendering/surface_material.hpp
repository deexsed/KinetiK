#pragma once

#include <kinetik/serialization/mesh_material.hpp>
#include <kinetik/world/surface_finish.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace kinetik::rendering {

// Opaque sRGB swatches for editor controls. Unknown finish IDs are rejected.
[[nodiscard]] constexpr std::array<std::uint8_t, 3> surfaceColorSrgb(world::SurfaceFinish finish)
{
    switch (finish) {
    case world::SurfaceFinish::chalk: return {0xe6, 0xe2, 0xd6};
    case world::SurfaceFinish::clay: return {0xbd, 0x62, 0x44};
    case world::SurfaceFinish::graphite: return {0x45, 0x4f, 0x5b};
    }
    throw std::invalid_argument{"Unknown surface finish"};
}

// The scene shader consumes linear factors. Finishes replace all material slots,
// independent of the original mesh's textures, UVs and emissive contribution.
[[nodiscard]] inline serialization::MeshMaterial surfaceMaterial(world::SurfaceFinish finish)
{
    const auto rgb = surfaceColorSrgb(finish);
    serialization::MeshMaterial material;
    for (std::size_t i = 0; i < rgb.size(); ++i) {
        const float value = rgb[i] / 255.0f;
        material.baseColor[i] = value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
    }
    material.metallic = finish == world::SurfaceFinish::graphite ? 0.25f : 0.0f;
    material.roughness = finish == world::SurfaceFinish::graphite ? 0.42f : 0.9f;
    return material;
}

} // namespace kinetik::rendering
