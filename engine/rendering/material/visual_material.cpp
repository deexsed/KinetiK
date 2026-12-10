#include <kinetik/core/file.hpp>
#include <kinetik/rendering/visual_material.hpp>

#include "visual_material_generated.h"

#include <flatbuffers/util.h>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <string_view>

namespace kinetik::rendering {
namespace {

constexpr std::uint16_t materialVersion = 1;
constexpr std::size_t minMaterialBytes = 16;
constexpr std::size_t maxMaterialBytes = 1024;
constexpr std::size_t maxTextureNameBytes = 255;
constexpr std::string_view textureExtension = ".ktx2";

char upperAscii(char character)
{
    return 'a' <= character && character <= 'z' ? static_cast<char>(character - ('a' - 'A')) : character;
}

bool isDeviceName(std::string_view stem)
{
    std::string upper{stem};
    std::ranges::transform(upper, upper.begin(), upperAscii);
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL" ||
        upper == "CONIN$" || upper == "CONOUT$") {
        return true;
    }
    if (!upper.starts_with("COM") && !upper.starts_with("LPT")) {
        return false;
    }
    const auto suffix = std::string_view{upper}.substr(3);
    return (suffix.size() == 1 && suffix.front() >= '0' && suffix.front() <= '9') ||
           suffix == "¹" || suffix == "²" || suffix == "³";
}

void validate(const VisualMaterial& value)
{
    if (!std::ranges::all_of(value.baseColorLinear, [](float component) {
            return std::isfinite(component) && component >= 0.0f && component <= 1.0f;
        })) {
        throw std::runtime_error{"Material baseColorLinear components must be finite and within [0, 1]"};
    }

    const auto& name = value.albedoTexture;
    if (name.size() > maxTextureNameBytes || !name.ends_with(textureExtension) ||
        std::ranges::any_of(name, [](unsigned char byte) { return byte < 32 || byte == 127; }) ||
        name.find_first_of("<>:\"/\\|?*") != std::string::npos) {
        throw std::runtime_error{"Material albedoTexture must be a single portable .ktx2 filename"};
    }
    auto stem = std::string_view{name}.substr(0, name.find('.'));
    const auto lastCharacter = stem.find_last_not_of(' ');
    if (lastCharacter == std::string_view::npos || isDeviceName(stem.substr(0, lastCharacter + 1))) {
        throw std::runtime_error{"Material albedoTexture must have a non-reserved filename stem"};
    }
    // FromUTF8 consumes a zero-terminated string and rejects truncated code points.
    const char* cursor = name.c_str();
    while (*cursor != '\0') {
        if (flatbuffers::FromUTF8(&cursor) < 0) {
            throw std::runtime_error{"Invalid UTF-8 in material albedoTexture"};
        }
    }
}

bool namesMatchIgnoringCase(const std::filesystem::path::string_type& a,
                            const std::filesystem::path::string_type& b)
{
#ifdef _WIN32
    const auto result = CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                             b.data(), static_cast<int>(b.size()), TRUE);
    if (result == 0) {
        throw std::runtime_error{"Cannot compare material albedo filenames"};
    }
    return result == CSTR_EQUAL;
#else
    return std::ranges::equal(a, b, {}, upperAscii, upperAscii);
#endif
}

} // namespace

VisualMaterial readVisualMaterial(const std::filesystem::path& path)
{
    const auto bytes = core::readBoundedFile(path, minMaterialBytes, maxMaterialBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read a compiled visual material within the size limit"};
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes->data());
    const auto size = flatbuffers::ReadScalar<flatbuffers::uoffset_t>(data);
    flatbuffers::Verifier::Options options{};
    options.max_depth = 4;
    options.max_tables = 4;
    flatbuffers::Verifier verifier{data, bytes->size(), options};
    if (size != bytes->size() - sizeof(size) || !material::VerifySizePrefixedMaterialBuffer(verifier)) {
        throw std::runtime_error{"Invalid KMAT FlatBuffer"};
    }
    const auto& compiled = *material::GetSizePrefixedMaterial(data);
    if (compiled.version() != materialVersion) {
        throw std::runtime_error{"Unsupported KMAT material version"};
    }
    const auto& color = *compiled.base_color_linear();
    VisualMaterial value{{color.r(), color.g(), color.b(), color.a()}, compiled.albedo_texture()->str()};
    validate(value);
    return value;
}

std::filesystem::path resolveMaterialAlbedo(const std::filesystem::path& directory, const VisualMaterial& value)
{
    validate(value);
    const auto& name = value.albedoTexture;
    const std::filesystem::path filename{std::u8string{name.begin(), name.end()}};
    std::filesystem::path resolved;
    std::error_code error;
    const auto parent = directory.empty() ? std::filesystem::path{"."} : directory;
    std::filesystem::directory_iterator entry{parent, error};
    const std::filesystem::directory_iterator end;
    for (; !error && entry != end; entry.increment(error)) {
        const auto actual = entry->path().filename();
        if (actual == filename) {
            if (!std::filesystem::is_regular_file(entry->symlink_status(error))) {
                throw std::runtime_error{"Material albedoTexture must resolve to a regular file"};
            }
            resolved = entry->path();
        } else if (namesMatchIgnoringCase(actual.native(), filename.native())) {
            throw std::runtime_error{"Material albedoTexture case does not uniquely match its filename"};
        }
    }
    if (error) {
        throw std::runtime_error{"Cannot inspect the material albedo directory"};
    }
    if (resolved.empty()) {
        throw std::runtime_error{"Material albedoTexture file is missing"};
    }
    return resolved;
}

void writeVisualMaterial(std::ostream& output, const VisualMaterial& value)
{
    validate(value);
    flatbuffers::FlatBufferBuilder builder;
    const auto& rgba = value.baseColorLinear;
    const material::LinearRgba color{rgba[0], rgba[1], rgba[2], rgba[3]};
    const auto texture = builder.CreateString(value.albedoTexture);
    const auto resource = material::CreateMaterial(builder, materialVersion, &color, texture);
    material::FinishSizePrefixedMaterialBuffer(builder, resource);
    if (!output.write(reinterpret_cast<const char*>(builder.GetBufferPointer()),
                      static_cast<std::streamsize>(builder.GetSize()))) {
        throw std::runtime_error{"Cannot write the compiled visual material"};
    }
}

} // namespace kinetik::rendering
