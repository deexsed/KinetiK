#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/mesh.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

using kinetik::serialization::Mesh;
using kinetik::serialization::MeshVertex;

constexpr std::size_t vertexCount = 3;
constexpr auto positionStride = sizeof(float) * MeshVertex{}.position.size();
constexpr auto texcoordStride = sizeof(float) * MeshVertex{}.texcoord.size();
constexpr auto normalStride = sizeof(float) * MeshVertex{}.normal.size();
constexpr auto bufferBytes = vertexCount * (positionStride + texcoordStride + normalStride);

bool isPackedFloatAttribute(const cgltf_accessor* accessor, cgltf_type type, std::size_t stride,
                            const cgltf_buffer& buffer)
{
    return accessor && !accessor->is_sparse && !accessor->normalized &&
           accessor->component_type == cgltf_component_type_r_32f && accessor->type == type &&
           accessor->count == vertexCount && accessor->offset == 0 && accessor->stride == stride &&
           accessor->buffer_view && accessor->buffer_view->buffer == &buffer &&
           accessor->buffer_view->size == vertexCount * stride && !accessor->buffer_view->has_meshopt_compression;
}

Mesh importTriangle(const std::filesystem::path& path)
{
    const auto bytes = kinetik::core::readBoundedFile(path, 1, 64 * 1024);
    if (!bytes) {
        throw std::runtime_error{bytes.error() == kinetik::core::FileReadError::incompleteRead
            ? "Cannot read the triangle glTF"
            : "Cannot open triangle glTF, or file size is invalid"};
    }
    const std::string_view json{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    if (json.contains('\0') || !nlohmann::json::accept(json)) {
        throw std::runtime_error{"Invalid UTF-8 JSON in the triangle glTF"};
    }

    const cgltf_options options{};
    cgltf_data* parsed{};
    if (cgltf_parse(&options, json.data(), json.size(), &parsed) != cgltf_result_success) {
        throw std::runtime_error{"Cannot parse the triangle glTF"};
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data{parsed, cgltf_free};
    if (data->file_type != cgltf_file_type_gltf || data->meshes_count != 1 ||
        data->meshes[0].primitives_count != 1 || data->buffers_count != 1 ||
        data->buffer_views_count != 3 || data->accessors_count != 3 ||
        data->extensions_required_count != 0) {
        throw std::runtime_error{"Expected one embedded and uncompressed glTF triangle"};
    }
    const auto& primitive = data->meshes[0].primitives[0];
    const auto* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    const auto* texcoords = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
    const auto* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
    const auto& buffer = data->buffers[0];
    if (primitive.type != cgltf_primitive_type_triangles || primitive.indices || primitive.attributes_count != 3 ||
        !isPackedFloatAttribute(positions, cgltf_type_vec3, positionStride, buffer) ||
        !isPackedFloatAttribute(texcoords, cgltf_type_vec2, texcoordStride, buffer) ||
        !isPackedFloatAttribute(normals, cgltf_type_vec3, normalStride, buffer)) {
        throw std::runtime_error{"The triangle requires packed FLOAT VEC3 POSITION, FLOAT VEC2 TEXCOORD_0 and FLOAT VEC3 NORMAL"};
    }
    std::array<const cgltf_buffer_view*, 3> views{positions->buffer_view, texcoords->buffer_view, normals->buffer_view};
    std::ranges::sort(views, {}, &cgltf_buffer_view::offset);
    std::size_t nextOffset = 0;
    for (const auto* view : views) {
        if (view->offset != nextOffset) {
            throw std::runtime_error{"The triangle must use three contiguous views of one embedded buffer"};
        }
        nextOffset += view->size;
    }
    constexpr std::string_view uriPrefix = "data:application/octet-stream;base64,";
    constexpr auto encodedBytes = ((bufferBytes + 2) / 3) * 4;
    const std::string_view uri{buffer.uri ? buffer.uri : ""};
    if (buffer.size != bufferBytes || !uri.starts_with(uriPrefix) ||
        uri.size() != uriPrefix.size() + encodedBytes) {
        throw std::runtime_error{"The triangle must use one embedded buffer of the expected size"};
    }
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        throw std::runtime_error{"The embedded triangle buffer is invalid"};
    }
    Mesh result;
    result.vertices.resize(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i) {
        auto& vertex = result.vertices[i];
        if (!cgltf_accessor_read_float(positions, i, vertex.position.data(), vertex.position.size()) ||
            !cgltf_accessor_read_float(texcoords, i, vertex.texcoord.data(), vertex.texcoord.size()) ||
            !cgltf_accessor_read_float(normals, i, vertex.normal.data(), vertex.normal.size())) {
            throw std::runtime_error{"Invalid glTF triangle attribute"};
        }
    }
    result.indices = {0, 1, 2};
    result.primitives = {{0, 3}};
    return result;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc != 3) {
        throw std::runtime_error{"Usage: kinetik-forge-mesh <triangle.gltf> <triangle.kmesh>"};
    }
    const auto mesh = importTriangle(std::filesystem::path{argv[1]});
    std::ostringstream compiled;
    kinetik::serialization::writeMesh(compiled, mesh);
    const auto bytes = compiled.view();
    std::ofstream output{std::filesystem::path{argv[2]}, std::ios::binary | std::ios::trunc};
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write the compiled triangle mesh"};
    }
    std::cout << "compiled_mesh vertices=" << mesh.vertices.size() << " indices=" << mesh.indices.size()
              << " size=" << bytes.size() << '\n';
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
