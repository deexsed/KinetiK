#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/triangle_mesh.hpp>
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

using kinetik::serialization::TriangleMesh;

constexpr auto vertexCount = TriangleMesh{}.positions.size();
constexpr auto positionStride = sizeof(float) * TriangleMesh{}.positions.front().size();
constexpr auto texcoordStride = sizeof(float) * TriangleMesh{}.texcoords.front().size();
constexpr auto positionBytes = vertexCount * positionStride;
constexpr auto texcoordBytes = vertexCount * texcoordStride;

bool isPackedFloatAttribute(const cgltf_accessor* accessor, cgltf_type type, std::size_t stride,
                            const cgltf_buffer& buffer)
{
    return accessor && !accessor->is_sparse && !accessor->normalized &&
           accessor->component_type == cgltf_component_type_r_32f && accessor->type == type &&
           accessor->count == vertexCount && accessor->offset == 0 && accessor->stride == stride &&
           accessor->buffer_view && accessor->buffer_view->buffer == &buffer &&
           accessor->buffer_view->size == vertexCount * stride && !accessor->buffer_view->has_meshopt_compression;
}

TriangleMesh importTriangle(const std::filesystem::path& path)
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
        data->buffer_views_count != 2 || data->accessors_count != 2 ||
        data->extensions_required_count != 0) {
        throw std::runtime_error{"Expected one embedded and uncompressed glTF triangle"};
    }
    const auto& primitive = data->meshes[0].primitives[0];
    const auto* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    const auto* texcoords = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
    const auto& buffer = data->buffers[0];
    if (primitive.type != cgltf_primitive_type_triangles || primitive.indices || primitive.attributes_count != 2 ||
        !isPackedFloatAttribute(positions, cgltf_type_vec3, positionStride, buffer) ||
        !isPackedFloatAttribute(texcoords, cgltf_type_vec2, texcoordStride, buffer)) {
        throw std::runtime_error{"The triangle must have three packed FLOAT VEC3 POSITION and FLOAT VEC2 TEXCOORD_0 values"};
    }
    const auto positionOffset = positions->buffer_view->offset;
    const auto texcoordOffset = texcoords->buffer_view->offset;
    const bool contiguous = (positionOffset == 0 && texcoordOffset == positionBytes) ||
                            (texcoordOffset == 0 && positionOffset == texcoordBytes);
    constexpr std::string_view uriPrefix = "data:application/octet-stream;base64,";
    constexpr auto bufferBytes = positionBytes + texcoordBytes;
    constexpr auto encodedBytes = ((bufferBytes + 2) / 3) * 4;
    const std::string_view uri{buffer.uri ? buffer.uri : ""};
    if (!contiguous || buffer.size != bufferBytes || !uri.starts_with(uriPrefix) ||
        uri.size() != uriPrefix.size() + encodedBytes) {
        throw std::runtime_error{"The triangle must use two contiguous views of one embedded buffer"};
    }
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        throw std::runtime_error{"The embedded triangle buffer is invalid"};
    }
    const auto readAttribute = [](const cgltf_accessor* accessor, auto& attribute) {
        for (std::size_t i = 0; i < attribute.size(); ++i) {
            auto& vertex = attribute[i];
            if (!cgltf_accessor_read_float(accessor, i, vertex.data(), vertex.size())) {
                throw std::runtime_error{"Invalid glTF triangle attribute"};
            }
        }
    };
    TriangleMesh result{};
    readAttribute(positions, result.positions);
    readAttribute(texcoords, result.texcoords);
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
    kinetik::serialization::writeTriangleMesh(compiled, mesh);
    const auto bytes = compiled.view();
    std::ofstream output{std::filesystem::path{argv[2]}, std::ios::binary | std::ios::trunc};
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write the compiled triangle mesh"};
    }
    std::cout << "compiled_mesh vertices=" << mesh.positions.size()
              << " size=" << kinetik::serialization::triangleMeshSizeBytes << '\n';
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
