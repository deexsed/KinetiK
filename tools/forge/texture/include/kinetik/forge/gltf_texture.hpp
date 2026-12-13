#pragma once

#include <kinetik/serialization/mesh_material.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace kinetik::forge {

inline constexpr std::size_t maxGltfTextureSourceBytes = 64 * 1024 * 1024;
inline constexpr std::size_t maxGltfTextureDimension = 4096;

// Compiles a static PNG or JPEG borrowed for the call. Returns a 2D KTX2 with
// the original dimensions, upper-left origin, and a complete mip pyramid.
// Color roles use sRGB ETC1S/BasisLZ. Data roles use linear UASTC. Normal
// maps keep their RGB channels and their downsampled normals are renormalized.
// Invalid input, unsupported dimensions, and codec failures throw std::runtime_error.
[[nodiscard]] std::vector<std::byte> compileGltfTexture(std::span<const std::byte> source,
                                                      serialization::TextureRole role);

// Reads bounded PNG/JPEG dimensions (width, height) without decoding pixels.
// An accepted header does not guarantee successful pixel decoding.
[[nodiscard]] std::array<unsigned, 2> gltfTextureExtent(std::span<const std::byte> source);

// Both inputs must use equal dimensions, UVs, repeat addressing and linear mip
// filtering. Returns linear AO/Roughness/Metallic in RGB. Input lifetime,
// limits and errors match compileGltfTexture. Unequal dimensions throw.
[[nodiscard]] std::vector<std::byte> compileGltfOrm(std::span<const std::byte> metallicRoughness,
                                                   std::span<const std::byte> occlusion);

} // namespace kinetik::forge
