#pragma once

#include <array>
#include <filesystem>
#include <iosfwd>
#include <string>

namespace kinetik::rendering {

struct VisualMaterial {
    std::array<float, 4> baseColorLinear{};
    std::string albedoTexture;
};

// Reads a complete compiled material and returns owned values. The path uses the native filesystem encoding.
// Throws std::runtime_error for inaccessible, oversized or invalid resources.
[[nodiscard]] VisualMaterial readVisualMaterial(const std::filesystem::path& path);

// Resolves the validated albedo filename as a regular file in the supplied directory.
// Throws std::runtime_error if the file is missing, has a different case or is case-ambiguous.
[[nodiscard]] std::filesystem::path resolveMaterialAlbedo(const std::filesystem::path& directory,
                                                           const VisualMaterial& material);

// Writes a compiled material after validating all fields. Each RGBA component is linear and within [0, 1].
// The texture reference is a UTF-8 filename in the same directory as the material.
// The stream is borrowed during the call. Throws std::runtime_error on validation and I/O failures.
void writeVisualMaterial(std::ostream& output, const VisualMaterial& material);

} // namespace kinetik::rendering
