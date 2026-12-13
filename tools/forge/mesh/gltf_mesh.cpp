#include <charconv>
#include <limits>
#include <string_view>

namespace {

// cgltf's defaults use the process locale for floats and unchecked C integer
// conversions. Import uses JSON numbers regardless of the Studio locale.
template<class Number>
Number gltfNumber(const char* text, Number invalid)
{
    const std::string_view characters{text};
    const auto end = characters.data() + characters.size();
    Number result{};
    const auto parsed = std::from_chars(characters.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end ? result : invalid;
}

} // namespace

#define CGLTF_ATOI(text) gltfNumber((text), std::numeric_limits<int>::max())
#define CGLTF_ATOLL(text) gltfNumber((text), std::numeric_limits<long long>::max())
#define CGLTF_ATOF(text) gltfNumber((text), std::numeric_limits<float>::quiet_NaN())
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <kinetik/forge/gltf_mesh.hpp>

#include <kinetik/core/file.hpp>
#include <meshoptimizer.h>
#include <nlohmann/json.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace kinetik::forge {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace serialization;

constexpr std::size_t maxJsonBytes = 8 * 1024 * 1024;
constexpr std::size_t maxBufferBytes = 128 * 1024 * 1024;
constexpr std::size_t maxGlbBytes = 12 + 8 + maxJsonBytes + 8 + maxBufferBytes;
constexpr std::size_t maxRecords = 16'384;
constexpr std::size_t maxNodeDepth = 128;
constexpr std::size_t maxBuffers = 256;
constexpr std::size_t maxImages = 256;
constexpr std::size_t maxImageBytes = 64 * 1024 * 1024;
constexpr std::size_t maxImageSetBytes = 128 * 1024 * 1024;

[[noreturn]] void invalid(std::string_view reason)
{
    throw std::runtime_error{std::string{reason}};
}

[[noreturn]] void fileError(std::string_view reason, const fs::path& path)
{
    const auto bytes = path.generic_u8string();
    throw std::runtime_error{std::string{reason} + ": " +
        std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()}};
}

bool isDeviceName(const fs::path& component)
{
    std::wstring_view stem = component.native();
    stem = stem.substr(0, stem.find(L'.'));
    const auto last = stem.find_last_not_of(L' ');
    if (last == stem.npos) {
        return false;
    }
    stem = stem.substr(0, last + 1);
    const auto matches = [](std::wstring_view part, std::wstring_view name) {
        return part.size() == name.size() &&
            CompareStringOrdinal(part.data(), static_cast<int>(part.size()), name.data(),
                                 static_cast<int>(name.size()), TRUE) == CSTR_EQUAL;
    };
    if (matches(stem, L"CON") || matches(stem, L"AUX") || matches(stem, L"NUL") || matches(stem, L"PRN") ||
        matches(stem, L"CONIN$") || matches(stem, L"CONOUT$")) {
        return true;
    }
    return stem.size() == 4 && (matches(stem.substr(0, 3), L"COM") || matches(stem.substr(0, 3), L"LPT")) &&
        std::wstring_view{L"0123456789¹²³"}.contains(stem.back());
}

void requirePathType(const fs::path& path, bool directory)
{
    const auto flags = GetFileAttributesW(path.c_str());
    const auto typeMatches = ((flags & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
    const bool valid = flags != INVALID_FILE_ATTRIBUTES && typeMatches &&
        (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) == 0;
    if (!valid) {
        fileError(directory ? "Expected a glTF directory without a link" :
                             "Expected a regular glTF file without a link", path);
    }
}

fs::path resolveInput(const fs::path& root, const fs::path& relative)
{
    if (relative.empty() || relative.has_root_path() || !relative.has_filename()) {
        invalid("Expected a glTF file path relative to the source root");
    }
    for (const auto& component : relative) {
        const auto name = component.generic_u8string();
        if (name == u8"." || name == u8"..") {
            continue;
        }
        if (name.empty() || name.ends_with(u8'.') || name.ends_with(u8' ') ||
            name.find_first_of(u8"<>:\"|?*") != std::u8string::npos ||
            std::ranges::any_of(name, [](char8_t value) { return value < 32; })) {
            fileError("Invalid glTF path component", relative);
        }
        if (isDeviceName(component)) {
            fileError("Windows device name in glTF input path", relative);
        }
    }
    const auto normal = relative.lexically_normal();
    if (!normal.has_filename() || *normal.begin() == ".." || normal == ".") {
        fileError("glTF file path must stay inside the source root", relative);
    }
    auto current = root;
    for (auto component = normal.begin(); component != normal.end(); ++component) {
        current /= *component;
        requirePathType(current, std::next(component) != normal.end());
        WIN32_FIND_DATAW actual{};
        const auto lookup = FindFirstFileW(current.c_str(), &actual);
        if (lookup == INVALID_HANDLE_VALUE) {
            fileError("Cannot resolve the glTF path component", current);
        }
        FindClose(lookup);
        if (component->native() != actual.cFileName) {
            fileError("glTF reference must match the exact filename spelling", current);
        }
    }
    return current;
}

constexpr int hexValue(char value)
{
    constexpr std::string_view lower = "0123456789abcdef";
    constexpr std::string_view upper = "0123456789ABCDEF";
    const auto index = lower.find(value);
    const auto digit = index != std::string_view::npos ? index : upper.find(value);
    return digit == std::string_view::npos ? -1 : static_cast<int>(digit);
}

fs::path relativeUri(std::string_view uri)
{
    if (uri.empty() || uri.front() == '/' || uri.find_first_of(":#?\\") != std::string_view::npos) {
        invalid("Expected a relative glTF file URI without a query or fragment");
    }
    std::u8string bytes;
    bytes.reserve(uri.size());
    for (std::size_t i = 0; i < uri.size(); ++i) {
        auto value = static_cast<unsigned char>(uri[i]);
        if (value == '%') {
            if (uri.size() - i < 3) {
                invalid("Invalid percent encoding in glTF file URI");
            }
            const int high = hexValue(uri[i + 1]);
            const int low = hexValue(uri[i + 2]);
            if (high < 0 || low < 0) {
                invalid("Invalid percent encoding in glTF file URI");
            }
            value = static_cast<unsigned char>(16 * high + low);
            if (value == '/' || value == '\\') {
                invalid("Encoded path separator in glTF file URI");
            }
            i += 2;
        }
        if (value < 32 || value == 127) {
            invalid("Control character in glTF file URI");
        }
        bytes.push_back(static_cast<char8_t>(value));
    }
    const int length = static_cast<int>(bytes.size());
    const auto* input = reinterpret_cast<const char*>(bytes.data());
    const int wideSize = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input, length, nullptr, 0);
    if (wideSize <= 0) {
        invalid("Invalid UTF-8 in glTF file URI");
    }
    std::wstring path(static_cast<std::size_t>(wideSize), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input, length, path.data(), wideSize) != wideSize) {
        invalid("Cannot decode the glTF file URI");
    }
    return fs::path{path};
}

// Both views borrow the original document for the entire cgltf lifetime.
struct GltfContainer {
    std::string_view json;
    std::span<std::byte> bin;
};

GltfContainer splitDocument(std::span<std::byte> bytes, bool binary)
{
    const auto text = [](std::span<const std::byte> data) {
        return std::string_view{reinterpret_cast<const char*>(data.data()), data.size()};
    };
    if (!binary) return {text(bytes), {}};

    const auto word = [&]() {
        std::uint32_t value{};
        if (bytes.size() < sizeof(value)) invalid("Truncated GLB header");
        std::memcpy(&value, bytes.data(), sizeof(value));
        bytes = bytes.subspan(sizeof(value));
        if constexpr (std::endian::native == std::endian::big) return std::byteswap(value);
        return value;
    };
    const auto length = bytes.size();
    if (word() != 0x46546c67 || word() != 2 || word() != length) {
        invalid("Expected a GLB 2.0 header matching the file length");
    }
    GltfContainer result{};
    for (std::size_t index = 0; !bytes.empty(); ++index) {
        const auto size = word();
        const auto kind = word();
        if (size % 4 || size > bytes.size() || index >= maxRecords) invalid("Invalid GLB chunk bounds");
        const auto payload = bytes.first(size);
        bytes = bytes.subspan(size);
        if (kind == 0x4e4f534a) { // JSON
            if (index != 0 || !size || size > maxJsonBytes) invalid("Invalid GLB JSON chunk");
            result.json = text(payload);
        } else if (kind == 0x004e4942) { // BIN
            if (index != 1 || !size || size > maxBufferBytes) invalid("Invalid GLB BIN chunk");
            result.bin = payload;
        } else if (index == 0) {
            invalid("GLB must start with a JSON chunk");
        }
        // Unknown extension chunks after JSON are skipped within the validated file budget.
    }
    if (result.json.empty()) invalid("Missing GLB JSON chunk");
    return result;
}

void loadEmbedded(cgltf_buffer& buffer, std::string_view uri, const cgltf_options& options)
{
    constexpr std::string_view octetPrefix = "data:application/octet-stream;base64,";
    constexpr std::string_view gltfPrefix = "data:application/gltf-buffer;base64,";
    if (uri.starts_with(octetPrefix)) {
        uri.remove_prefix(octetPrefix.size());
    } else if (uri.starts_with(gltfPrefix)) {
        uri.remove_prefix(gltfPrefix.size());
    } else {
        invalid("Unsupported embedded glTF buffer URI");
    }
    const auto padding = (3 - buffer.size % 3) % 3;
    const auto digits = ((buffer.size + 2) / 3) * 4 - padding;
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (uri.size() != digits + padding || uri.substr(0, digits).find_first_not_of(alphabet) != uri.npos ||
        uri.substr(digits).find_first_not_of('=') != uri.npos) {
        invalid("Invalid Base64 data in glTF buffer");
    }
    if (cgltf_load_buffer_base64(&options, buffer.size, uri.data(), &buffer.data) != cgltf_result_success) {
        invalid("Cannot decode embedded glTF buffer");
    }
    buffer.data_free_method = cgltf_data_free_method_memory_free;
}

void loadBuffers(cgltf_data& data, const Json& document, const fs::path& root, const fs::path& relativeSource,
                 const cgltf_options& options, std::span<std::byte> bin, std::vector<GltfSourceFile>& dependencies)
{
    if (!document.contains("buffers") || !document["buffers"].is_array() ||
        data.buffers_count == 0 || data.buffers_count > maxBuffers ||
        data.buffers_count != document["buffers"].size()) {
        invalid("Invalid glTF buffer table");
    }
    std::size_t total = 0;
    for (std::size_t i = 0; i < data.buffers_count; ++i) {
        auto& buffer = data.buffers[i];
        const auto& descriptor = document["buffers"][i];
        if (!descriptor.is_object() || !descriptor.contains("byteLength") ||
            !descriptor["byteLength"].is_number_unsigned() ||
            descriptor["byteLength"] != buffer.size || buffer.size == 0 || buffer.size > maxBufferBytes - total) {
            invalid("Invalid glTF buffer size or URI");
        }
        total += buffer.size;
        if (i == 0 && !bin.empty()) {
            if (descriptor.contains("uri") || buffer.size > bin.size() || bin.size() - buffer.size > 3 ||
                !std::ranges::all_of(bin.subspan(buffer.size), [](std::byte b) { return b == std::byte{}; })) {
                invalid("GLB BIN must match buffer zero with at most three zero padding bytes");
            }
            buffer.data = bin.data();
            continue;
        }
        if (!descriptor.contains("uri") || !descriptor["uri"].is_string()) {
            invalid("Missing glTF buffer URI or GLB BIN chunk");
        }
        const auto& uri = descriptor["uri"].get_ref<const std::string&>();
        if (uri.starts_with("data:")) {
            loadEmbedded(buffer, uri, options);
        } else {
            const auto relative = relativeSource.parent_path() / relativeUri(uri);
            const auto path = resolveInput(root, relative);
            auto loaded = core::readBoundedFile(path, buffer.size, buffer.size);
            if (!loaded) {
                fileError("Cannot read a glTF buffer of the declared size", path);
            }
            auto& file = dependencies.emplace_back(GltfSourceKind::buffer, relative.lexically_normal(),
                                                   std::move(*loaded));
            buffer.data = file.bytes.data();
        }
    }
}

void validateBufferViews(const cgltf_data& data, const Json& document)
{
    const auto views = document.find("bufferViews");
    if (views == document.end() && !data.buffer_views_count) return;
    if (views == document.end() || !views->is_array() || views->size() != data.buffer_views_count ||
        views->size() > maxRecords) {
        invalid("Invalid glTF buffer view table");
    }
    for (std::size_t i = 0; i < data.buffer_views_count; ++i) {
        const auto& view = data.buffer_views[i];
        const auto& descriptor = (*views)[i];
        const auto matches = [&](std::string_view key, std::size_t expected) {
            const auto field = descriptor.find(key);
            return field != descriptor.end() && field->is_number_unsigned() && *field == expected;
        };
        // cgltf converts negative offsets to zero. Validate the original numbers
        // before any image or geometry reads from the buffer, excluding BIN padding.
        if (view.has_meshopt_compression || !view.buffer || !view.buffer->data ||
            !matches("buffer", static_cast<std::size_t>(view.buffer - data.buffers)) ||
            !matches("byteLength", view.size) || (descriptor.contains("byteOffset") && !matches("byteOffset", view.offset)) ||
            view.offset > view.buffer->size || view.size == 0 || view.size > view.buffer->size - view.offset ||
            (descriptor.contains("byteStride") && (!matches("byteStride", view.stride) ||
                view.stride < 4 || view.stride > 252 || view.stride % 4 != 0))) {
            invalid("Unsupported or out-of-bounds glTF buffer view");
        }
    }
}

void loadImages(const cgltf_data& data, const Json& document, const fs::path& root, const fs::path& relativeSource,
                std::vector<GltfSourceFile>& dependencies)
{
    const auto images = document.find("images");
    if (images == document.end() && data.images_count == 0) {
        return;
    }
    if (images == document.end() || !images->is_array() || images->size() != data.images_count ||
        data.images_count > maxImages) {
        invalid("Invalid glTF image table");
    }
    constexpr std::array png{std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'},
                             std::byte{0x0D}, std::byte{0x0A}, std::byte{0x1A}, std::byte{0x0A}};
    constexpr std::array jpeg{std::byte{0xFF}, std::byte{0xD8}, std::byte{0xFF}};
    std::size_t total = 0;
    for (std::size_t i = 0; i < images->size(); ++i) {
        const auto& image = (*images)[i];
        if (!image.is_object() || image.contains("uri") == image.contains("bufferView")) {
            invalid("A glTF image requires exactly one URI or bufferView");
        }
        const auto limit = std::min(maxImageBytes, maxImageSetBytes - total);
        const auto mime = image.find("mimeType");
        auto relative = relativeSource;
        std::vector<std::byte> bytes;
        if (image.contains("bufferView")) {
            const auto& index = image["bufferView"];
            if (!index.is_number_unsigned() || index.get<std::uint64_t>() >= data.buffer_views_count ||
                mime == image.end() || (*mime != "image/png" && *mime != "image/jpeg")) {
                invalid("Embedded glTF image requires a valid bufferView and PNG or JPEG MIME type");
            }
            const auto slot = index.get<std::size_t>();
            const auto& view = data.buffer_views[slot];
            const auto& descriptor = document.at("bufferViews").at(slot);
            if (data.images[i].buffer_view != &view || view.stride || descriptor.contains("byteStride") ||
                descriptor.contains("target") || view.size < png.size() || view.size > limit) {
                invalid("Invalid embedded glTF image view or size");
            }
            const std::span content{static_cast<const std::byte*>(view.buffer->data) + view.offset, view.size};
            bytes.assign(content.begin(), content.end());
        } else {
            if (!image["uri"].is_string()) invalid("Invalid glTF image URI");
            relative = relativeSource.parent_path() / relativeUri(image["uri"].get_ref<const std::string&>());
            const auto path = resolveInput(root, relative);
            auto loaded = core::readBoundedFile(path, png.size(), limit);
            if (!loaded) fileError("Cannot read the glTF image within the import size limit", path);
            bytes = std::move(*loaded);
        }
        const auto prefix = std::span{bytes};
        const bool isPng = std::ranges::equal(prefix.first(png.size()), png);
        const bool isJpeg = std::ranges::equal(prefix.first(jpeg.size()), jpeg);
        if ((!isPng && !isJpeg) || (mime != image.end() && *mime != (isPng ? "image/png" : "image/jpeg"))) {
            fileError("Expected a PNG or JPEG glTF image matching its declared MIME type", relative);
        }
        total += bytes.size();
        dependencies.emplace_back(GltfSourceKind::image, relative.lexically_normal(), std::move(bytes));
    }
}

void validateAccessors(const cgltf_data& data)
{
    for (std::size_t i = 0; i < data.accessors_count; ++i) {
        const auto& accessor = data.accessors[i];
        const auto* view = accessor.buffer_view;
        const auto componentSize = cgltf_component_size(accessor.component_type);
        const auto elementSize = cgltf_calc_size(accessor.type, accessor.component_type);
        if (accessor.is_sparse || !view || accessor.count == 0 || accessor.count > maxMeshIndices ||
            componentSize == 0 || elementSize == 0 || accessor.stride < elementSize ||
            accessor.stride % componentSize != 0 || accessor.offset % componentSize != 0 ||
            view->offset % componentSize != 0 || accessor.offset > view->size ||
            elementSize > view->size - accessor.offset ||
            accessor.count - 1 > (view->size - accessor.offset - elementSize) / accessor.stride) {
            invalid("Unsupported, unaligned, or out-of-bounds glTF accessor");
        }
    }
}

void validateModel(cgltf_data& data)
{
    if (data.animations_count || data.skins_count || data.extensions_required_count) {
        invalid("Static glTF import does not support animations, skins, or required extensions");
    }
    if (data.nodes_count > maxRecords || data.meshes_count > maxRecords || data.scenes_count > maxRecords ||
        data.materials_count > maxRecords || data.accessors_count > maxRecords) {
        invalid("glTF document exceeds the static import record limit");
    }
    for (std::size_t i = 0; i < data.nodes_count; ++i) {
        const auto& node = data.nodes[i];
        if (node.has_mesh_gpu_instancing || node.weights || node.skin) {
            invalid("Static glTF import does not support GPU instancing, morph weights, or skins");
        }
        std::size_t depth = 0;
        for (auto* parent = node.parent; parent; parent = parent->parent) {
            if (++depth == maxNodeDepth) {
                invalid("glTF node hierarchy is cyclic or too deep");
            }
        }
    }
    std::size_t primitives = 0;
    std::size_t indices = 0;
    for (std::size_t i = 0; i < data.meshes_count; ++i) {
        const auto& mesh = data.meshes[i];
        if (mesh.weights || mesh.primitives_count > maxMeshPrimitives - primitives) {
            invalid("glTF mesh contains morph weights or too many primitives");
        }
        primitives += mesh.primitives_count;
        for (std::size_t j = 0; j < mesh.primitives_count; ++j) {
            const auto& primitive = mesh.primitives[j];
            if (primitive.type != cgltf_primitive_type_triangles ||
                primitive.targets_count || primitive.has_draco_mesh_compression) {
                invalid("Static glTF import requires uncompressed triangle lists without morph targets");
            }
            if (primitive.indices) {
                if (primitive.indices->count > maxMeshIndices - indices) {
                    invalid("glTF index table exceeds the static import limit");
                }
                indices += primitive.indices->count;
            }
        }
    }
    validateAccessors(data);
    if (cgltf_validate(&data) != cgltf_result_success) {
        invalid("Invalid glTF mesh, scene, or index data");
    }
}

using Vector = std::array<double, 3>;
using Matrix = std::array<double, 16>;
constexpr Matrix identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

Vector cross(const Vector& left, const Vector& right)
{
    return {left[1] * right[2] - left[2] * right[1], left[2] * right[0] - left[0] * right[2],
            left[0] * right[1] - left[1] * right[0]};
}

Matrix nodeToScene(const Matrix& parent, const cgltf_node& node)
{
    if (node.has_matrix && (node.has_translation || node.has_rotation || node.has_scale)) {
        invalid("glTF node must use either a matrix or TRS");
    }
    if (node.has_rotation) {
        const auto& q = node.rotation;
        const auto length = std::hypot(std::hypot(static_cast<double>(q[0]), q[1]),
                                       std::hypot(static_cast<double>(q[2]), q[3]));
        if (!std::isfinite(length) || std::abs(length - 1.0) > 1e-4) {
            invalid("glTF rotation quaternion must have unit length");
        }
    }
    std::array<float, 16> local{};
    cgltf_node_transform_local(&node, local.data());
    if (local[3] != 0 || local[7] != 0 || local[11] != 0 || local[15] != 1) {
        invalid("glTF node matrix must be affine");
    }
    Matrix result{};
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            for (std::size_t k = 0; k < 4; ++k) {
                result[column * 4 + row] += parent[k * 4 + row] * local[column * 4 + k];
            }
        }
    }
    if (!std::ranges::all_of(result, [](double value) { return std::isfinite(value); })) {
        invalid("Non-finite glTF node transform");
    }
    return result;
}

struct NormalTransform {
    std::array<Vector, 3> cofactor;
    bool mirrored;
};

NormalTransform normalTransform(const Matrix& matrix)
{
    const Vector x{matrix[0], matrix[1], matrix[2]};
    const Vector y{matrix[4], matrix[5], matrix[6]};
    const Vector z{matrix[8], matrix[9], matrix[10]};
    const auto c0 = cross(y, z);
    const auto determinant = x[0] * c0[0] + x[1] * c0[1] + x[2] * c0[2];
    if (!std::isfinite(determinant) || determinant == 0) {
        invalid("glTF mesh transform must be invertible");
    }
    return {{c0, cross(z, x), cross(x, y)}, determinant < 0};
}

float finiteFloat(double value)
{
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
        invalid("Non-finite glTF vertex attribute");
    }
    return static_cast<float>(value);
}

const cgltf_accessor* findAttribute(const cgltf_primitive& primitive, cgltf_attribute_type type)
{
    const cgltf_accessor* found = nullptr;
    for (std::size_t i = 0; i < primitive.attributes_count; ++i) {
        const auto& attribute = primitive.attributes[i];
        if (attribute.type == type && attribute.index == 0) {
            if (found) {
                invalid("Duplicate glTF vertex attribute");
            }
            found = attribute.data;
        }
    }
    return found;
}

bool isFloatVector(const cgltf_accessor* accessor, cgltf_type type)
{
    return accessor && accessor->component_type == cgltf_component_type_r_32f &&
        accessor->type == type && !accessor->normalized;
}

bool isTexcoord(const cgltf_accessor& accessor)
{
    return accessor.type == cgltf_type_vec2 &&
        ((accessor.component_type == cgltf_component_type_r_32f && !accessor.normalized) ||
         ((accessor.component_type == cgltf_component_type_r_8u ||
           accessor.component_type == cgltf_component_type_r_16u) && accessor.normalized));
}

std::array<float, 4> transformTangent(const std::array<float, 4>& tangent, const Matrix& transform,
                                     const Vector& normal, bool mirrored)
{
    const auto [x, y, z, handedness] = tangent;
    const auto unitLength = std::hypot(static_cast<double>(x), y, z);
    if (!std::isfinite(unitLength) || std::abs(unitLength - 1.0) > 1e-4 ||
        (handedness != -1.0f && handedness != 1.0f)) {
        invalid("glTF tangent must be a unit vector with a handedness of -1 or +1");
    }
    Vector world;
    for (std::size_t row = 0; row < world.size(); ++row) {
        world[row] = transform[row] * x + transform[4 + row] * y + transform[8 + row] * z;
    }
    const auto length = std::hypot(world[0], world[1], world[2]);
    if (!std::isfinite(length) || length == 0.0) {
        invalid("Invalid transformed glTF tangent");
    }
    for (auto& component : world) {
        component /= length;
    }
    const auto parallel = world[0] * normal[0] + world[1] * normal[1] + world[2] * normal[2];
    for (std::size_t axis = 0; axis < world.size(); ++axis) {
        world[axis] -= parallel * normal[axis];
    }
    const auto projectedLength = std::hypot(world[0], world[1], world[2]);
    if (projectedLength <= std::numeric_limits<double>::epsilon()) {
        invalid("glTF normal and tangent do not form a tangent frame");
    }
    return {static_cast<float>(world[0] / projectedLength), static_cast<float>(world[1] / projectedLength),
            static_cast<float>(world[2] / projectedLength), mirrored ? -handedness : handedness};
}

enum class MaterialImport { meshOnly, visual };

void validateMaterialTexcoords(const cgltf_material& material, const cgltf_accessor* uv)
{
    const auto& pbr = material.pbr_metallic_roughness;
    for (const auto* view : {&pbr.base_color_texture, &pbr.metallic_roughness_texture, &material.normal_texture,
                            &material.occlusion_texture, &material.emissive_texture}) {
        if (view->texture && (!uv || view->texcoord != 0 ||
            (view->has_transform && view->transform.has_texcoord && view->transform.texcoord != 0))) {
            invalid("glTF material textures require TEXCOORD_0");
        }
    }
}

void appendPrimitive(Mesh& output, const cgltf_data& data, const cgltf_primitive& primitive,
                     const Matrix& transform, const NormalTransform& normals, MaterialImport materials)
{
    const auto* position = findAttribute(primitive, cgltf_attribute_type_position);
    const auto* normal = findAttribute(primitive, cgltf_attribute_type_normal);
    const auto* uv = findAttribute(primitive, cgltf_attribute_type_texcoord);
    const auto* tangent = findAttribute(primitive, cgltf_attribute_type_tangent);
    if (!isFloatVector(position, cgltf_type_vec3) || !isFloatVector(normal, cgltf_type_vec3) ||
        (uv && !isTexcoord(*uv)) || (tangent && !isFloatVector(tangent, cgltf_type_vec4))) {
        invalid("Unsupported glTF vertex attributes: expected POSITION, NORMAL, optional TEXCOORD_0 and TANGENT");
    }
    const auto attributes = std::span{primitive.attributes, primitive.attributes_count};
    if (materials == MaterialImport::visual && std::ranges::any_of(attributes, [](const auto& attribute) {
            return attribute.type == cgltf_attribute_type_color;
        })) {
        invalid("Static glTF materials do not support vertex colors");
    }
    if (primitive.material) {
        validateMaterialTexcoords(*primitive.material, uv);
        if (materials == MaterialImport::visual && primitive.material->normal_texture.texture && !tangent) {
            invalid("glTF normal textures require an authored TANGENT attribute");
        }
    }
    if (materials == MaterialImport::visual && primitive.mappings_count != 0) {
        invalid("Static glTF materials do not support material variants");
    }
    const auto* indices = primitive.indices;
    const auto indexCount = indices ? indices->count : position->count;
    if (indexCount == 0 || indexCount % 3 != 0 || (indices && indices->normalized) ||
        position->count > maxMeshVertices - output.vertices.size() ||
        indexCount > maxMeshIndices - output.indices.size() || output.primitives.size() == maxMeshPrimitives) {
        invalid("Invalid glTF triangle index count or output mesh limit exceeded");
    }
    const auto firstVertex = static_cast<std::uint32_t>(output.vertices.size());
    const auto firstIndex = output.indices.size();
    for (std::size_t i = 0; i < position->count; ++i) {
        MeshVertex source{};
        if (!cgltf_accessor_read_float(position, i, source.position.data(), source.position.size()) ||
            !cgltf_accessor_read_float(normal, i, source.normal.data(), source.normal.size()) ||
            (uv && !cgltf_accessor_read_float(uv, i, source.texcoord.data(), source.texcoord.size())) ||
            (tangent && !cgltf_accessor_read_float(tangent, i, source.tangent.data(), source.tangent.size()))) {
            invalid("Cannot read glTF vertex attributes");
        }
        const auto normalLength = std::hypot(static_cast<double>(source.normal[0]), source.normal[1], source.normal[2]);
        if (!std::isfinite(normalLength) || std::abs(normalLength - 1.0) > 1e-4) {
            invalid("glTF vertex normal must have unit length");
        }
        MeshVertex vertex{};
        Vector direction{};
        for (std::size_t row = 0; row < 3; ++row) {
            double coordinate = transform[12 + row];
            for (std::size_t column = 0; column < 3; ++column) {
                coordinate += transform[column * 4 + row] * source.position[column];
                direction[row] += normals.cofactor[column][row] * source.normal[column];
            }
            vertex.position[row] = finiteFloat(coordinate);
        }
        const auto length = std::hypot(direction[0], direction[1], direction[2]);
        if (!std::isfinite(length) || length == 0) {
            invalid("Invalid transformed glTF normal");
        }
        Vector transformedNormal;
        for (std::size_t row = 0; row < transformedNormal.size(); ++row) {
            // A normalized inverse-transpose needs only the determinant sign.
            transformedNormal[row] = direction[row] / (normals.mirrored ? -length : length);
            vertex.normal[row] = static_cast<float>(transformedNormal[row]);
        }
        if (tangent) {
            vertex.tangent = transformTangent(source.tangent, transform, transformedNormal, normals.mirrored);
        }
        vertex.texcoord = {finiteFloat(source.texcoord[0]), finiteFloat(source.texcoord[1])};
        output.vertices.push_back(vertex);
    }
    for (std::size_t i = 0; i < indexCount; ++i) {
        const auto index = indices ? cgltf_accessor_read_index(indices, i) : i;
        if (index >= position->count) {
            invalid("glTF index references a missing vertex");
        }
        output.indices.push_back(firstVertex + static_cast<std::uint32_t>(index));
    }
    if (normals.mirrored) {
        for (std::size_t i = firstIndex; i < output.indices.size(); i += 3) {
            std::swap(output.indices[i + 1], output.indices[i + 2]);
        }
    }
    const auto slot = primitive.material ? static_cast<std::uint32_t>(primitive.material - data.materials)
                                         : noMeshMaterial;
    output.primitives.push_back({static_cast<std::uint32_t>(firstIndex), static_cast<std::uint32_t>(indexCount), slot});
}

std::vector<unsigned char> protectSeams(std::span<const MeshVertex> vertices)
{
    std::vector<std::uint32_t> positions(vertices.size());
    meshopt_generatePositionRemap(positions.data(), vertices.front().position.data(), vertices.size(), sizeof(MeshVertex));
    std::vector<unsigned char> locks(vertices.size());
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto& other = vertices[positions[i]];
        if (vertices[i].texcoord != other.texcoord || vertices[i].tangent[3] != other.tangent[3]) {
            locks[i] = meshopt_SimplifyVertex_Protect;
            locks[positions[i]] = meshopt_SimplifyVertex_Protect;
        }
    }
    return locks;
}

// A collapse can preserve 3D winding but flip a UV chart or flatten it
// into a line. Keep each corner's original set of allowed UV orientations,
// including mirrored and deliberately degenerate texture coordinates.
unsigned char uvOrientation(std::span<const MeshVertex> vertices, std::span<const std::uint32_t, 3> triangle)
{
    const auto& a = vertices[triangle[0]].texcoord;
    const auto& b = vertices[triangle[1]].texcoord;
    const auto& c = vertices[triangle[2]].texcoord;
    const auto area = (double{b[0]} - a[0]) * (double{c[1]} - a[1]) -
                      (double{b[1]} - a[1]) * (double{c[0]} - a[0]);
    return area > 0 ? 1 : area < 0 ? 2 : 4;
}

std::vector<unsigned char> uvOrientations(std::span<const MeshVertex> vertices,
                                          std::span<const std::uint32_t> base)
{
    std::vector<unsigned char> orientations(vertices.size());
    for (std::size_t i = 0; i < base.size(); i += 3) {
        const auto triangle = base.subspan(i).first<3>();
        const auto sign = uvOrientation(vertices, triangle);
        for (const auto index : triangle) {
            orientations[index] |= sign;
        }
    }
    return orientations;
}

bool checkAndLockUvFolds(std::span<const MeshVertex> vertices, std::span<const std::uint32_t> candidate,
                         std::span<const unsigned char> orientations, std::span<unsigned char> locks)
{
    bool valid = true;
    for (std::size_t i = 0; i < candidate.size(); i += 3) {
        const auto triangle = candidate.subspan(i).first<3>();
        const auto sign = uvOrientation(vertices, triangle);
        if (std::ranges::any_of(triangle, [&](auto index) { return !(orientations[index] & sign); })) {
            valid = false;
            for (const auto corner : triangle) {
                locks[corner] |= meshopt_SimplifyVertex_Lock;
            }
        }
    }
    return valid;
}

// Lock one ring in the original mesh, independent of triangle order. Locking
// only the surviving corners still lets their neighbours collapse onto them.
void lockNeighbours(std::span<const std::uint32_t> base, std::vector<unsigned char>& locks)
{
    const auto affected = locks;
    const auto locked = [&](auto index) { return (affected[index] & meshopt_SimplifyVertex_Lock) != 0; };
    for (std::size_t i = 0; i < base.size(); i += 3) {
        const auto triangle = base.subspan(i).first<3>();
        if (std::ranges::any_of(triangle, locked)) {
            for (const auto index : triangle) {
                locks[index] |= meshopt_SimplifyVertex_Lock;
            }
        }
    }
}

// appendPrimitive emits disjoint vertex blocks. Rebase each primitive locally
// so cache optimisation and simplification scale with its own vertex count.
void optimizeMesh(Mesh& mesh)
{
    constexpr auto minimumIndices = 32u * 3;
    if (std::ranges::none_of(mesh.primitives, [](const MeshPrimitive& p) { return p.indexCount >= minimumIndices; })) {
        return;
    }
    std::vector<std::uint32_t> compiled;
    auto budget = maxMeshIndices - mesh.indices.size();
    compiled.reserve(mesh.indices.size() + std::min(budget, mesh.indices.size() * 3 / 4));
    std::vector<std::uint32_t> simplified;
    for (auto& primitive : mesh.primitives) {
        auto base = std::span{mesh.indices}.subspan(primitive.firstIndex, primitive.indexCount);
        primitive.firstIndex = static_cast<std::uint32_t>(compiled.size());
        if (base.size() < minimumIndices) {
            compiled.append_range(base);
            continue;
        }
        const auto [first, last] = std::ranges::minmax(base);
        const auto vertices = std::span{mesh.vertices}.subspan(first, last - first + 1);
        for (auto& index : base) {
            index -= first;
        }
        const auto append = [&](std::span<const std::uint32_t> indices) {
            const auto offset = compiled.size();
            compiled.resize(offset + indices.size());
            meshopt_optimizeVertexCache(compiled.data() + offset, indices.data(), indices.size(), vertices.size());
            for (auto& index : std::span{compiled}.subspan(offset)) {
                index += first;
            }
        };
        append(base);
        // Use the original at every level so the error bound never compounds.
        // Lock open edges at material boundaries. Weight UVs, normal and tangent
        // components in MeshVertex order to retain surface detail.
        static_assert(sizeof(MeshVertex) == 12 * sizeof(float));
        // Weight one texture repeat like the full [-1, 1] change of a normal
        // component. Position error dominates, with UV seams protected separately.
        constexpr std::array weights{.125f, .125f, .0625f, .0625f, .0625f, .03125f, .03125f, .03125f, 1.f};
        constexpr std::array errors{.005f, .02f};
        constexpr auto worthwhile = [](std::size_t count, std::size_t previous) {
            return count <= previous * 15 / 16;
        };
        constexpr auto options = meshopt_SimplifyLockBorder | meshopt_SimplifyPermissive;
        auto locks = protectSeams(vertices);
        const auto orientations = uvOrientations(vertices, base);
        simplified.resize(base.size());
        auto previous = base.size();
        for (std::size_t i = 0; i < errors.size() && budget >= 3; ++i) {
            const auto target = base.size() / (6u << i) * 3;
            const auto simplify = [&] {
                return meshopt_simplifyWithAttributes(simplified.data(), base.data(), base.size(),
                    vertices.front().position.data(), vertices.size(), sizeof(MeshVertex),
                    vertices.front().texcoord.data(), sizeof(MeshVertex), weights.data(), weights.size(), locks.data(),
                    target, errors[i], options, nullptr);
            };
            auto count = simplify();
            if (!checkAndLockUvFolds(vertices, std::span{simplified}.first(count), orientations, locks)) {
                lockNeighbours(base, locks);
                count = simplify();
                if (!checkAndLockUvFolds(vertices, std::span{simplified}.first(count), orientations, locks)) {
                    break;
                }
            }
            // A small intermediate reduction can unlock a useful far level.
            // Never use the larger far error for a medium-distance draw.
            if (!count || count > budget || count >= previous || (i != 0 && !worthwhile(count, previous))) {
                break;
            }
            append(std::span{simplified}.first(count));
            primitive.lodIndexCounts[i] = static_cast<std::uint32_t>(count);
            budget -= count;
            previous = count;
        }
        const auto medium = primitive.lodIndexCounts[0];
        if (!primitive.lodIndexCounts[1] && !worthwhile(medium, base.size())) {
            compiled.resize(compiled.size() - medium);
            budget += medium;
            primitive.lodIndexCounts[0] = 0;
        }
    }
    mesh.indices = std::move(compiled);
    const auto used = meshopt_optimizeVertexFetch(mesh.vertices.data(), mesh.indices.data(), mesh.indices.size(),
                                                mesh.vertices.data(), mesh.vertices.size(), sizeof(MeshVertex));
    mesh.vertices.resize(used);
}

void appendNode(Mesh& output, const cgltf_data& data, const cgltf_node& node, const Matrix& parent,
                std::vector<bool>& visited, MaterialImport materials)
{
    const auto index = static_cast<std::size_t>(&node - data.nodes);
    if (visited[index]) {
        invalid("glTF scene references a node more than once");
    }
    visited[index] = true;
    const auto transform = nodeToScene(parent, node);
    if (node.mesh) {
        const auto normals = normalTransform(transform);
        for (std::size_t i = 0; i < node.mesh->primitives_count; ++i) {
            appendPrimitive(output, data, node.mesh->primitives[i], transform, normals, materials);
        }
    }
    for (std::size_t i = 0; i < node.children_count; ++i) {
        if (node.children[i]->parent != &node) {
            invalid("glTF scene node has multiple parents");
        }
        appendNode(output, data, *node.children[i], transform, visited, materials);
    }
}

const Json& textureDescriptor(const Json& document, std::string_view table, std::size_t index)
{
    const auto entries = document.find(table);
    if (entries == document.end() || !entries->is_array() || index >= entries->size() ||
        !(*entries)[index].is_object()) {
        invalid("Invalid glTF texture reference table");
    }
    return (*entries)[index];
}

std::size_t textureImage(const Json& info, const Json& document, const cgltf_texture_view& view, const cgltf_data& data)
{
    const auto& imageTexture = *view.texture;
    if (view.has_transform || imageTexture.has_basisu || imageTexture.has_webp || imageTexture.extensions_count ||
        !imageTexture.image || imageTexture.image->extensions_count) {
        invalid("Static glTF materials require PNG or JPEG textures without texture extensions");
    }
    const auto matchesIndex = [](const Json& object, std::string_view key, std::size_t index) {
        const auto value = object.find(key);
        return value != object.end() && value->is_number_integer() && value->get<std::uint64_t>() == index;
    };
    const auto textureIndex = static_cast<std::size_t>(view.texture - data.textures);
    if (!matchesIndex(info, "index", textureIndex)) {
        invalid("Invalid glTF texture index");
    }
    if (info.contains("texCoord") && !matchesIndex(info, "texCoord", 0)) {
        invalid("glTF texture requires TEXCOORD_0");
    }
    if (const auto extensions = info.find("extensions");
        extensions != info.end() && (!extensions->is_object() || !extensions->empty())) {
        invalid("Static glTF materials do not support texture extensions");
    }
    const auto& texture = textureDescriptor(document, "textures", textureIndex);
    const auto imageIndex = static_cast<std::size_t>(imageTexture.image - data.images);
    if (!matchesIndex(texture, "source", imageIndex)) {
        invalid("Invalid glTF texture image index");
    }
    if (const auto* sampler = view.texture->sampler) {
        const auto index = static_cast<std::size_t>(sampler - data.samplers);
        if (sampler->extensions_count || !matchesIndex(texture, "sampler", index)) {
            invalid("Invalid glTF texture sampler index");
        }
        const auto& descriptor = textureDescriptor(document, "samplers", index);
        const std::array<std::pair<std::string_view, std::size_t>, 4> supported{{
            {"wrapS", cgltf_wrap_mode_repeat}, {"wrapT", cgltf_wrap_mode_repeat},
            {"magFilter", cgltf_filter_type_linear}, {"minFilter", cgltf_filter_type_linear_mipmap_linear}}};
        for (const auto& [key, value] : supported) {
            if (descriptor.contains(key) && !matchesIndex(descriptor, key, value)) {
                invalid("Static glTF materials require repeat wrapping and linear filtering with linear mipmaps");
            }
        }
    } else if (texture.contains("sampler")) {
        invalid("Invalid glTF texture sampler index");
    }
    return imageIndex;
}

float occlusionStrength(const Json& info)
{
    const auto strength = info.find("strength");
    if (strength == info.end()) {
        return 1.0f;
    }
    if (!strength->is_number()) {
        invalid("Invalid glTF occlusionTexture strength. Expected a number");
    }
    const auto value = strength->get<double>();
    if (!(value >= 0.0 && value <= 1.0)) {
        invalid("glTF occlusionTexture strength is out of range");
    }
    return static_cast<float>(value);
}

MeshMaterial visualMaterial(const cgltf_material& material, const Json& source, const Json& document, const cgltf_data& data,
                            std::size_t firstImageDependency, std::span<decltype(MeshMaterial::textures)> imageSlots,
                            std::vector<GltfTextureSource>& textures)
{
    if (const auto extensions = source.find("extensions");
        extensions != source.end() && (!extensions->is_object() || !extensions->empty())) {
        invalid("Static glTF materials do not support material extensions");
    }
    if (material.double_sided || (source.contains("doubleSided") && source["doubleSided"] != false)) {
        invalid("Static glTF materials do not support double-sided shading");
    }
    const auto& pbr = material.pbr_metallic_roughness;
    MeshMaterial result;
    // cgltf falls back to opaque for unrecognized alphaMode tokens and compares raw string bytes.
    if (const auto mode = source.find("alphaMode"); mode != source.end() && *mode != "OPAQUE") {
        if (*mode == "MASK") {
            result.alphaMode = AlphaMode::mask;
        } else if (*mode == "BLEND") {
            result.alphaMode = AlphaMode::blend;
        } else {
            invalid("Invalid glTF alphaMode. Expected OPAQUE, MASK or BLEND");
        }
    }
    if (const auto cutoff = source.find("alphaCutoff"); cutoff != source.end()) {
        if (!cutoff->is_number()) {
            invalid("Invalid glTF alphaCutoff. Expected a number");
        }
        const auto value = cutoff->get<double>();
        if (!std::isfinite(value) || value < 0.0 || value > std::numeric_limits<float>::max()) {
            invalid("glTF alphaCutoff is out of range");
        }
        result.alphaCutoff = static_cast<float>(value);
    }
    std::ranges::copy(pbr.base_color_factor, result.baseColor.begin());
    result.metallic = pbr.metallic_factor;
    result.roughness = pbr.roughness_factor;
    if (material.normal_texture.texture) {
        result.normalScale = material.normal_texture.scale;
    }
    std::ranges::copy(material.emissive_factor, result.emissive.begin());
    if (!validMeshMaterialFactors(result)) {
        invalid("Invalid glTF base color, metallic, roughness, emissive or normal scale factor");
    }
    const auto pbrInfo = source.find("pbrMetallicRoughness");
    if (pbrInfo != source.end() && !pbrInfo->is_object()) {
        invalid("Invalid glTF pbrMetallicRoughness");
    }
    const auto bind = [&](TextureRole role, const cgltf_texture_view& view, const Json& owner, std::string_view key) {
        const auto info = owner.find(key);
        if (info == owner.end() && !view.texture) return;
        if (info == owner.end() || !info->is_object() || !view.texture) {
            invalid("Invalid glTF " + std::string{key} + " index");
        }
        const auto image = textureImage(*info, document, view, data);
        if (role == TextureRole::occlusion) result.occlusionStrength = occlusionStrength(*info);
        const auto index = static_cast<std::size_t>(role);
        auto& slot = imageSlots[image][index];
        if (!slot) {
            slot = static_cast<std::uint32_t>(textures.size());
            textures.push_back({firstImageDependency + image, role});
        }
        result.textures[index] = slot;
    };
    if (pbrInfo != source.end()) {
        bind(TextureRole::baseColor, pbr.base_color_texture, *pbrInfo, "baseColorTexture");
        bind(TextureRole::metallicRoughness, pbr.metallic_roughness_texture, *pbrInfo, "metallicRoughnessTexture");
    }
    bind(TextureRole::normal, material.normal_texture, source, "normalTexture");
    bind(TextureRole::emissive, material.emissive_texture, source, "emissiveTexture");
    bind(TextureRole::occlusion, material.occlusion_texture, source, "occlusionTexture");
    return result;
}

void importMaterials(GltfModel& output, const cgltf_data& data, const Json& document, std::size_t firstImageDependency)
{
    const auto source = document.find("materials");
    std::vector slots(data.materials_count, noMeshMaterial);
    std::vector<decltype(MeshMaterial::textures)> imageSlots(data.images_count);
    for (auto& primitive : output.mesh.primitives) {
        const auto original = primitive.materialSlot;
        if (original == noMeshMaterial) {
            continue;
        }
        auto& slot = slots[original];
        if (slot == noMeshMaterial) {
            if (source == document.end() || !source->is_array() || source->size() != data.materials_count ||
                !(*source)[original].is_object()) {
                invalid("Invalid glTF material table");
            }
            const auto& material = data.materials[original];
            const auto& descriptor = (*source)[original];
            slot = static_cast<std::uint32_t>(output.materials.size());
            output.materials.push_back(visualMaterial(material, descriptor, document, data, firstImageDependency,
                                                      imageSlots, output.textureSources));
        }
        primitive.materialSlot = slot;
    }
}

} // namespace

struct PreparedGltfModel::Source {
    Source(const fs::path& root, const fs::path& relativeSource, bool snapshotImages);
    [[nodiscard]] GltfModel compile(MaterialImport materials) const;

    std::vector<GltfSourceFile> dependencies;
    std::size_t firstImageDependency{};
    Json document;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data{nullptr, cgltf_free};
};

PreparedGltfModel::Source::Source(const fs::path& root, const fs::path& relativeSource, bool snapshotImages)
{
    requirePathType(root, true);
    const auto source = resolveInput(root, relativeSource);
    const auto extension = source.extension().native();
    const bool binary = extension.size() == 4 &&
        CompareStringOrdinal(extension.data(), 4, L".glb", 4, TRUE) == CSTR_EQUAL;
    auto bytes = core::readBoundedFile(source, 1, binary ? maxGlbBytes : maxJsonBytes);
    if (!bytes) {
        fileError("Cannot read glTF document within the import size limit", source);
    }
    dependencies.reserve(1 + maxBuffers + (snapshotImages ? maxImages : 0));
    const auto path = relativeSource.lexically_normal();
    auto& documentBytes = dependencies.emplace_back(GltfSourceKind::document, path, std::move(*bytes)).bytes;
    const auto [json, bin] = splitDocument(documentBytes, binary);
    const auto checkDepth = [](int depth, Json::parse_event_t, Json&) {
        if (depth > 128) {
            invalid("glTF JSON nesting exceeds the import limit");
        }
        return true;
    };
    document = Json::parse(json, checkDepth, false);
    if (json.contains('\0') || !document.is_object() || !document.contains("asset") ||
        !document["asset"].is_object() || !document["asset"].contains("version") || document["asset"]["version"] != "2.0") {
        invalid("Expected UTF-8 glTF 2.0 JSON");
    }

    const cgltf_options options{};
    cgltf_data* parsed = nullptr;
    if (cgltf_parse(&options, json.data(), json.size(), &parsed) != cgltf_result_success) {
        fileError("Cannot parse glTF JSON", source);
    }
    data.reset(parsed);
    loadBuffers(*data, document, root, path, options, bin, dependencies);
    validateBufferViews(*data, document);
    firstImageDependency = dependencies.size();
    if (snapshotImages) {
        loadImages(*data, document, root, path, dependencies);
    }
}

GltfModel PreparedGltfModel::Source::compile(MaterialImport materials) const
{
    validateModel(*data);
    const auto* scene = data->scene ? data->scene : (data->scenes_count == 1 ? data->scenes : nullptr);
    if (!scene) {
        invalid("glTF must select a scene or contain a single scene");
    }
    GltfModel output;
    std::vector<bool> visited(data->nodes_count);
    for (std::size_t i = 0; i < scene->nodes_count; ++i) {
        appendNode(output.mesh, *data, *scene->nodes[i], identity, visited, materials);
    }
    if (output.mesh.primitives.empty()) {
        invalid("glTF scene has no triangle mesh");
    }
    if (materials == MaterialImport::visual) {
        if (data->images_count != dependencies.size() - firstImageDependency) {
            throw std::logic_error{"Visual glTF import requires snapshotted image bytes"};
        }
        importMaterials(output, *data, document, firstImageDependency);
    }
    optimizeMesh(output.mesh);
    return output;
}

PreparedGltfModel::PreparedGltfModel(std::unique_ptr<Source> source) : source_{std::move(source)} {}
PreparedGltfModel::~PreparedGltfModel() = default;
PreparedGltfModel::PreparedGltfModel(PreparedGltfModel&&) noexcept = default;
PreparedGltfModel& PreparedGltfModel::operator=(PreparedGltfModel&&) noexcept = default;

std::span<const GltfSourceFile> PreparedGltfModel::dependencies() const noexcept
{
    return source_ ? std::span<const GltfSourceFile>{source_->dependencies} : std::span<const GltfSourceFile>{};
}

Mesh PreparedGltfModel::compileMesh() const
{
    if (!source_) {
        throw std::logic_error{"Cannot compile a moved-from glTF snapshot"};
    }
    return source_->compile(MaterialImport::meshOnly).mesh;
}

GltfModel PreparedGltfModel::compileVisual() const
{
    if (!source_) {
        throw std::logic_error{"Cannot compile a moved-from glTF snapshot"};
    }
    return source_->compile(MaterialImport::visual);
}

PreparedGltfModel prepareGltfModel(const fs::path& root, const fs::path& relativeSource)
{
    return PreparedGltfModel{std::make_unique<PreparedGltfModel::Source>(root, relativeSource, true)};
}

Mesh importGltfMesh(const fs::path& root, const fs::path& relativeSource)
{
    return PreparedGltfModel::Source{root, relativeSource, false}.compile(MaterialImport::meshOnly).mesh;
}

} // namespace kinetik::forge
