#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <kinetik/serialization/triangle_mesh.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using kinetik::serialization::TriangleMesh;

TriangleMesh importTriangle(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary | std::ios::ate};
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > 64 * 1024) {
        throw std::runtime_error{"Invalid size for the triangle glTF"};
    }
    std::vector<char> json(static_cast<std::size_t>(size));
    if (!input.seekg(0) || !input.read(json.data(), size)) {
        throw std::runtime_error{"Cannot read the triangle glTF"};
    }
    if (std::ranges::contains(json, '\0') || !nlohmann::json::accept(json)) {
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
        data->buffer_views_count != 1 || data->accessors_count != 1 ||
        data->extensions_required_count != 0) {
        throw std::runtime_error{"Expected one embedded and uncompressed glTF triangle"};
    }
    const auto& primitive = data->meshes[0].primitives[0];
    const auto* accessor = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    const auto& buffer = data->buffers[0];
    constexpr auto positionBytes = sizeof(float) * 3 * 3;
    if (primitive.type != cgltf_primitive_type_triangles || primitive.indices || !accessor ||
        accessor->is_sparse || accessor->component_type != cgltf_component_type_r_32f ||
        accessor->type != cgltf_type_vec3 || accessor->count != 3 || accessor->offset != 0 ||
        accessor->stride != sizeof(float) * 3 || !accessor->buffer_view ||
        accessor->buffer_view->offset != 0 || accessor->buffer_view->size != positionBytes ||
        accessor->buffer_view->has_meshopt_compression || buffer.size != positionBytes ||
        !buffer.uri || !std::string_view{buffer.uri}.starts_with("data:application/octet-stream;base64,")) {
        throw std::runtime_error{"The triangle must have three tightly packed FLOAT VEC3 positions"};
    }
    if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success ||
        cgltf_validate(data.get()) != cgltf_result_success) {
        throw std::runtime_error{"The embedded triangle buffer is invalid"};
    }
    TriangleMesh result{};
    for (std::size_t i = 0; i < result.positions.size(); ++i) {
        auto& position = result.positions[i];
        if (!cgltf_accessor_read_float(accessor, i, position.data(), position.size())) {
            throw std::runtime_error{"Invalid glTF position"};
        }
    }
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
    std::ofstream output{std::filesystem::path{argv[2]}, std::ios::binary | std::ios::trunc};
    kinetik::serialization::writeTriangleMesh(output, mesh);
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
