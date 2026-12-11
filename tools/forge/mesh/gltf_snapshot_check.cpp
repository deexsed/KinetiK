#include <kinetik/forge/gltf_mesh.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

namespace fs = std::filesystem;
using kinetik::forge::GltfSourceKind;
using kinetik::forge::prepareGltfModel;

void check(bool condition, const char* detail)
{
    if (!condition) {
        throw std::runtime_error{detail};
    }
}

void writeDocument(const fs::path& path, std::string_view imageUri)
{
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    output << R"({
        "asset":{"version":"2.0"},
        "scenes":[{"nodes":[0]}], "nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":0}]}],
        "accessors":[
            {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
            {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}
        ],
        "bufferViews":[
            {"buffer":0,"byteLength":36},
            {"buffer":0,"byteOffset":36,"byteLength":36},
            {"buffer":0,"byteOffset":72,"byteLength":24}
        ],
        "buffers":[{"byteLength":96,"uri":"scene.bin"}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
        "textures":[{"source":0}], "images":[{"mimeType":"image/png","uri":")"
           << imageUri << R"("}]})";
    output.close();
    check(static_cast<bool>(output), "Cannot write the glTF snapshot fixture");
}

void writeBuffer(const fs::path& path, std::span<const float> geometry)
{
    const auto bytes = std::as_bytes(geometry);
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(static_cast<bool>(output), "Cannot write the external fixture buffer");
}

void rejects(const fs::path& root, const fs::path& source, std::string_view imageUri)
{
    writeDocument(root / source, imageUri);
    try {
        static_cast<void>(prepareGltfModel(root, source));
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"An invalid glTF image reference was accepted"};
}

} // namespace

int wmain(int argc, wchar_t** argv) try
{
    check(argc == 3, "Expected a fixture image and work directory");
    const fs::path root{argv[2]};
    const fs::path folder{L"Файлы модели"};
    const auto source = folder / L"Тест модели.gltf";
    const auto image = folder / L"Текстура цвета.png";
    const auto buffer = folder / "scene.bin";
    fs::create_directories(root / folder);
    fs::copy_file(argv[1], root / image, fs::copy_options::overwrite_existing);
    constexpr std::array geometry{0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 1.f};
    writeBuffer(root / buffer, geometry);

    constexpr auto encodedImage = "%D0%A2%D0%B5%D0%BA%D1%81%D1%82%D1%83%D1%80%D0%B0%20"
                                  "%D1%86%D0%B2%D0%B5%D1%82%D0%B0.png";
    writeDocument(root / source, encodedImage);
    const auto expected = kinetik::forge::importGltfMesh(root, source);
    auto prepared = prepareGltfModel(root, source);
    const auto files = prepared.dependencies();
    check(files.size() == 3, "Expected a document, external buffer and image in the snapshot");
    check(files[0].kind == GltfSourceKind::document && files[0].relativePath == source && !files[0].bytes.empty(),
          "Incorrect document dependency");
    check(files[1].kind == GltfSourceKind::buffer && files[1].relativePath == buffer &&
          files[1].bytes.size() == sizeof(geometry), "Incorrect external buffer dependency");
    check(files[2].kind == GltfSourceKind::image && files[2].relativePath == image &&
          files[2].bytes.size() == fs::file_size(root / image), "Incorrect image dependency");
    auto snapshot = std::move(prepared);
    check(prepared.dependencies().empty(), "Moved snapshot still exposes dependencies");
    fs::remove(root / buffer);
    fs::remove(root / image);
    check(snapshot.compileMesh() == expected, "Snapshot compiler re-read files or changed their geometry");
    check(snapshot.dependencies()[2].bytes.front() == std::byte{0x89}, "Snapshot lost the image bytes");

    writeBuffer(root / buffer, geometry);
    rejects(root, source, encodedImage);
    fs::copy_file(argv[1], root / image, fs::copy_options::overwrite_existing);
    rejects(root, source, "Текстура цвета.PNG");
    rejects(root, source, "../../triangle-albedo.png");
    rejects(root, source, "..%2FTriangle.png");
    rejects(root, source, "https://example.com/image.png");
    writeDocument(root / source, encodedImage);
    check(prepareGltfModel(root, source).compileMesh() == expected, "Valid snapshot no longer compiles");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
