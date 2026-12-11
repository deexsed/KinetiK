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
#include <nlohmann/json.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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
                 const cgltf_options& options, std::vector<GltfSourceFile>& dependencies)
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
            descriptor["byteLength"] != buffer.size || buffer.size == 0 || buffer.size > maxBufferBytes - total ||
            !descriptor.contains("uri") || !descriptor["uri"].is_string()) {
            invalid("Invalid glTF buffer size or URI");
        }
        total += buffer.size;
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
    for (const auto& image : *images) {
        if (!image.is_object() || !image.contains("uri") || !image["uri"].is_string() || image.contains("bufferView")) {
            invalid("Static glTF image import requires an external PNG or JPEG URI");
        }
        const auto relative = relativeSource.parent_path() / relativeUri(image["uri"].get_ref<const std::string&>());
        const auto path = resolveInput(root, relative);
        auto bytes = core::readBoundedFile(path, png.size(), std::min(maxImageBytes, maxImageSetBytes - total));
        if (!bytes) {
            fileError("Cannot read the glTF image within the import size limit", path);
        }
        const auto mime = image.find("mimeType");
        const auto prefix = std::span{*bytes};
        const bool isPng = std::ranges::equal(prefix.first(png.size()), png);
        const bool isJpeg = std::ranges::equal(prefix.first(jpeg.size()), jpeg);
        if ((!isPng && !isJpeg) || (mime != image.end() && *mime != (isPng ? "image/png" : "image/jpeg"))) {
            fileError("Expected a PNG or JPEG glTF image matching its declared MIME type", path);
        }
        total += bytes->size();
        dependencies.emplace_back(GltfSourceKind::image, relative.lexically_normal(), std::move(*bytes));
    }
}

void validateAccessors(const cgltf_data& data)
{
    for (std::size_t i = 0; i < data.buffer_views_count; ++i) {
        const auto& view = data.buffer_views[i];
        if (view.has_meshopt_compression || !view.buffer || !view.buffer->data ||
            view.offset > view.buffer->size || view.size == 0 || view.size > view.buffer->size - view.offset ||
            (view.stride != 0 && (view.stride < 4 || view.stride > 252 || view.stride % 4 != 0))) {
            invalid("Unsupported or out-of-bounds glTF buffer view");
        }
    }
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
        data.materials_count > maxRecords || data.buffer_views_count > maxRecords || data.accessors_count > maxRecords) {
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

bool isFloatVec3(const cgltf_accessor* accessor)
{
    return accessor && accessor->component_type == cgltf_component_type_r_32f &&
        accessor->type == cgltf_type_vec3 && !accessor->normalized;
}

bool isTexcoord(const cgltf_accessor& accessor)
{
    return accessor.type == cgltf_type_vec2 &&
        ((accessor.component_type == cgltf_component_type_r_32f && !accessor.normalized) ||
         ((accessor.component_type == cgltf_component_type_r_8u ||
           accessor.component_type == cgltf_component_type_r_16u) && accessor.normalized));
}

enum class MaterialImport { meshOnly, solid };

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
    if (!isFloatVec3(position) || !isFloatVec3(normal) || (uv && !isTexcoord(*uv))) {
        invalid("Unsupported glTF vertex attributes: expected POSITION, NORMAL, and optional TEXCOORD_0");
    }
    if (materials == MaterialImport::solid && findAttribute(primitive, cgltf_attribute_type_color)) {
        invalid("Solid glTF preview does not support vertex colors");
    }
    if (primitive.material) {
        validateMaterialTexcoords(*primitive.material, uv);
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
            (uv && !cgltf_accessor_read_float(uv, i, source.texcoord.data(), source.texcoord.size()))) {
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
        for (std::size_t row = 0; row < 3; ++row) {
            // A normalized inverse-transpose needs only the determinant sign.
            vertex.normal[row] = static_cast<float>(direction[row] / (normals.mirrored ? -length : length));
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

std::array<float, 4> solidColor(const cgltf_material& material, const Json& source)
{
    const auto mode = source.find("alphaMode");
    if (material.alpha_mode != cgltf_alpha_mode_opaque || (mode != source.end() && *mode != "OPAQUE")) {
        invalid("Solid glTF preview requires an opaque alpha mode");
    }
    if (const auto extensions = source.find("extensions");
        extensions != source.end() && (!extensions->is_object() || !extensions->empty())) {
        invalid("Solid glTF preview does not support material extensions");
    }
    const auto& pbr = material.pbr_metallic_roughness;
    if (pbr.base_color_texture.texture || pbr.metallic_roughness_texture.texture ||
        material.normal_texture.texture || material.occlusion_texture.texture || material.emissive_texture.texture) {
        invalid("Solid glTF preview does not support textured materials");
    }
    if (std::ranges::any_of(material.emissive_factor, [](float value) { return value != 0.0f; })) {
        invalid("Solid glTF preview does not support emissive factors");
    }
    std::array<float, 4> color{};
    std::ranges::copy(pbr.base_color_factor, color.begin());
    if (!std::ranges::all_of(color, [](float value) { return std::isfinite(value) && value >= 0.0f && value <= 1.0f; })) {
        invalid("Solid glTF baseColorFactor must contain finite values from 0 to 1");
    }
    return color;
}

void importSolidMaterials(GltfModel& output, const cgltf_data& data, const Json& document)
{
    const auto source = document.find("materials");
    std::vector slots(data.materials_count, noMeshMaterial);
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
            slot = static_cast<std::uint32_t>(output.materialColors.size());
            output.materialColors.push_back(solidColor(data.materials[original], (*source)[original]));
        }
        primitive.materialSlot = slot;
    }
}

} // namespace

struct PreparedGltfModel::Source {
    Source(const fs::path& root, const fs::path& relativeSource, bool snapshotImages);
    [[nodiscard]] GltfModel compile(MaterialImport materials) const;

    std::vector<GltfSourceFile> dependencies;
    Json document;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data{nullptr, cgltf_free};
};

PreparedGltfModel::Source::Source(const fs::path& root, const fs::path& relativeSource, bool snapshotImages)
{
    requirePathType(root, true);
    const auto source = resolveInput(root, relativeSource);
    auto bytes = core::readBoundedFile(source, 1, maxJsonBytes);
    if (!bytes) {
        fileError("Cannot read glTF JSON within the import size limit", source);
    }
    dependencies.reserve(1 + maxBuffers + (snapshotImages ? maxImages : 0));
    const auto path = relativeSource.lexically_normal();
    const auto& documentBytes = dependencies.emplace_back(GltfSourceKind::document, path, std::move(*bytes)).bytes;
    const std::string_view json{reinterpret_cast<const char*>(documentBytes.data()), documentBytes.size()};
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
    loadBuffers(*data, document, root, path, options, dependencies);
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
    if (materials == MaterialImport::solid) {
        importSolidMaterials(output, *data, document);
    }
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

GltfModel PreparedGltfModel::compileSolid() const
{
    if (!source_) {
        throw std::logic_error{"Cannot compile a moved-from glTF snapshot"};
    }
    return source_->compile(MaterialImport::solid);
}

PreparedGltfModel prepareGltfModel(const fs::path& root, const fs::path& relativeSource)
{
    return PreparedGltfModel{std::make_unique<PreparedGltfModel::Source>(root, relativeSource, true)};
}

Mesh importGltfMesh(const fs::path& root, const fs::path& relativeSource)
{
    return PreparedGltfModel::Source{root, relativeSource, false}.compile(MaterialImport::meshOnly).mesh;
}

GltfModel importSolidGltfModel(const fs::path& root, const fs::path& relativeSource)
{
    return PreparedGltfModel::Source{root, relativeSource, false}.compile(MaterialImport::solid);
}

} // namespace kinetik::forge
