#include <kinetik/forge/gltf_mesh.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using kinetik::forge::GltfSourceKind;
using kinetik::forge::PreparedGltfModel;
using kinetik::forge::prepareGltfModel;
using kinetik::serialization::AlphaMode;
using kinetik::serialization::TextureRole;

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

void writeBytes(const fs::path& path, std::span<const std::byte> bytes)
{
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    check(static_cast<bool>(output), "Cannot write binary fixture bytes");
}

void writeBuffer(const fs::path& path, std::span<const float> geometry)
{
    writeBytes(path, std::as_bytes(geometry));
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

void checkVisualMaterials(const fs::path& root, const fs::path& source, const fs::path& buffer,
                          std::string_view imageUri)
{
    constexpr std::array geometry{0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                  0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                  1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f};
    writeBuffer(root / buffer, geometry);
    std::string manifest = R"({
        "asset":{"version":"2.0"}, "scenes":[{"nodes":[0]}], "nodes":[{"mesh":0,"scale":[-2,3,1]}],
        "meshes":[{"primitives":[
            {"attributes":{"TANGENT":3,"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":0},
            {"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":1},
            {"attributes":{"POSITION":0,"NORMAL":1}}
        ]}],
        "accessors":[
            {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
            {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},
            {"bufferView":3,"componentType":5126,"count":3,"type":"VEC4"}
        ],
        "bufferViews":[
            {"buffer":0,"byteLength":36},
            {"buffer":0,"byteOffset":36,"byteLength":36},
            {"buffer":0,"byteOffset":72,"byteLength":24},
            {"buffer":0,"byteOffset":96,"byteLength":48}
        ],
        "buffers":[{"byteLength":144,"uri":"scene.bin"}],
        "materials":[
            {"alphaMode":"M\u0041SK","alphaCutoff":0.25,
                "pbrMetallicRoughness":{"baseColorFactor":[0.25,0.5,0.75,0.5],"metallicFactor":0.625,
                "roughnessFactor":0.375,"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},
                "normalTexture":{"index":1,"scale":0.75},"emissiveTexture":{"index":0},
                "occlusionTexture":{"index":1,"texCoord":0,"strength":0.625},
                "emissiveFactor":[0.5,0.25,0.125]},
            {"pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}
        ],
        "samplers":[{"magFilter":9729,"minFilter":9987,"wrapS":10497,"wrapT":10497}],
        "textures":[{"source":0},{"source":0,"sampler":0}], "images":[{"uri":")";
    manifest.append(imageUri).append(R"("}]})");
    const auto store = [&](std::string_view text) {
        std::ofstream output{root / source, std::ios::binary | std::ios::trunc};
        output << text;
        output.close();
        check(static_cast<bool>(output), "Could not write the visual glTF fixture");
    };
    store(manifest);
    const auto snapshot = prepareGltfModel(root, source);
    const auto model = snapshot.compileVisual();
    check(model.materials.size() == 2 && model.textureSources.size() == 5 && model.mesh.primitives.size() == 3,
          "glTF material and texture tables were not compacted by image and texture role");
    const auto& material = model.materials[0];
    check(material.baseColor == std::array{0.25f, 0.5f, 0.75f, 0.5f} &&
          material.emissive == std::array{0.5f, 0.25f, 0.125f} && material.metallic == 0.625f &&
          material.roughness == 0.375f && material.normalScale == 0.75f && material.occlusionStrength == 0.625f,
          "Visual import changed the authored glTF material factors");
    check(material.alphaMode == AlphaMode::mask && material.alphaCutoff == 0.25f,
          "Visual import lost the masked material settings");
    constexpr std::array roles{TextureRole::baseColor, TextureRole::metallicRoughness, TextureRole::normal,
                               TextureRole::emissive, TextureRole::occlusion};
    for (std::uint32_t index = 0; index < roles.size(); ++index) {
        const auto& texture = model.textureSources[index];
        check(material.textures[index] == index && texture.role == roles[index] && texture.dependencyIndex == 2 &&
              snapshot.dependencies()[texture.dependencyIndex].kind == GltfSourceKind::image,
              "Visual texture slot did not refer to the prepared image with the expected role");
    }
    check(model.materials[1].textures[0] == 0 && model.materials[1].metallic == 1.0f &&
          model.materials[1].roughness == 1.0f && model.materials[1].alphaMode == AlphaMode::opaque &&
          model.materials[1].alphaCutoff == 0.5f && model.materials[1].occlusionStrength == 0.0f &&
          !model.materials[1].textures[static_cast<std::size_t>(TextureRole::occlusion)] &&
          model.mesh.primitives[0].materialSlot == 0 &&
          model.mesh.primitives[1].materialSlot == 1 &&
          model.mesh.primitives[2].materialSlot == kinetik::serialization::noMeshMaterial,
          "Visual import changed the material assignment or the glTF defaults");
    check(model.mesh.vertices[1].position == std::array{-2.0f, 0.0f, 0.0f} && model.mesh.indices[1] == 2 &&
          model.mesh.vertices[0].normal == std::array{0.0f, 0.0f, 1.0f} &&
          model.mesh.vertices[0].tangent == std::array{-1.0f, 0.0f, 0.0f, -1.0f} &&
          model.mesh.vertices[3].tangent == std::array<float, 4>{},
          "Visual import did not transform the tangent basis and winding through a reflected node");

    const auto storeVariant = [&](std::string_view field, std::string_view replacement) {
        auto variant = manifest;
        const auto offset = variant.find(field);
        check(offset != std::string::npos, "Could not construct a glTF material variant");
        variant.replace(offset, field.size(), replacement);
        store(variant);
    };
    constexpr std::string_view alphaFields = R"("alphaMode":"M\u0041SK","alphaCutoff":0.25,)";
    for (const auto& [fields, mode, cutoff] : std::array{
             std::tuple{R"("alphaMode":"OPAQUE",)", AlphaMode::opaque, 0.5f},
             std::tuple{R"("alphaMode":"MASK",)", AlphaMode::mask, 0.5f},
             std::tuple{R"("alphaMode":"MASK","alphaCutoff":0,)", AlphaMode::mask, 0.0f},
             std::tuple{R"("alphaMode":"MASK","alphaCutoff":2,)", AlphaMode::mask, 2.0f},
             std::tuple{R"("alphaMode":"BLEND",)", AlphaMode::blend, 0.5f}}) {
        storeVariant(alphaFields, fields);
        const auto variant = prepareGltfModel(root, source).compileVisual();
        check(variant.materials.at(0).alphaMode == mode && variant.materials.at(0).alphaCutoff == cutoff,
              "Visual import changed glTF alpha mode or cutoff");
    }

    constexpr std::string_view occlusion = R"("occlusionTexture":{"index":1,"texCoord":0,"strength":0.625})";
    for (const auto& [field, strength] : std::array{
             std::pair{R"("occlusionTexture":{"index":1})", 1.0f},
             std::pair{R"("occlusionTexture":{"index":1,"strength":0})", 0.0f}}) {
        storeVariant(occlusion, field);
        const auto variant = prepareGltfModel(root, source).compileVisual();
        check(variant.materials.at(0).occlusionStrength == strength &&
              variant.materials.at(0).textures[static_cast<std::size_t>(TextureRole::occlusion)] == 4,
              "Visual import lost the occlusion map or strength");
    }

    const auto invalidVariant = [&](std::string_view field, std::string_view replacement, const char* diagnostic) {
        storeVariant(field, replacement);
        try {
            static_cast<void>(prepareGltfModel(root, source).compileVisual());
        } catch (const std::runtime_error& error) {
            check(std::string_view{error.what()}.contains(diagnostic), "Wrong diagnostic for unsupported glTF material");
            return;
        }
        throw std::runtime_error{"Unsupported visual glTF material was accepted"};
    };
    invalidVariant(R"("TANGENT":3,)", "", "require an authored TANGENT");
    invalidVariant(R"("wrapS":10497)", R"("wrapS":33071)", "repeat wrapping");
    invalidVariant(R"("emissiveFactor":[0.5,0.25,0.125])", R"("emissiveFactor":[1.5,0.25,0.125])",
                   "emissive or normal scale factor");
    invalidVariant(alphaFields, R"("alphaMode":"mask",)", "alphaMode");
    invalidVariant(alphaFields, R"("alphaMode":0,)", "alphaMode");
    invalidVariant(alphaFields, R"("alphaCutoff":"0.5",)", "alphaCutoff");
    invalidVariant(alphaFields, R"("alphaCutoff":false,)", "alphaCutoff");
    invalidVariant(alphaFields, R"("alphaCutoff":-1e-100,)", "alphaCutoff");
    invalidVariant(alphaFields, R"("alphaCutoff":1e100,)", "alphaCutoff");
    invalidVariant(occlusion, R"("occlusionTexture":{"index":1,"texCoord":1})", "TEXCOORD_0");
    invalidVariant(occlusion, R"("occlusionTexture":{"index":1,"strength":"0.5"})", "strength");
    invalidVariant(occlusion, R"("occlusionTexture":{"index":1,"strength":-0.01})", "strength");
    invalidVariant(occlusion, R"("occlusionTexture":{"index":1,"strength":1.01})", "strength");
    invalidVariant(occlusion, R"("occlusionTexture":{})", "occlusionTexture index");
    invalidVariant(occlusion, R"("occlusionTexture":{"index":2})", "Cannot parse glTF JSON");
    invalidVariant(R"("source":0,"sampler":0)", R"("source":1,"sampler":0)", "Cannot parse glTF JSON");
    invalidVariant(R"("source":0,"sampler":0)", R"("source":0,"sampler":1)", "Cannot parse glTF JSON");
    invalidVariant(R"("magFilter":9729)", R"("magFilter":0)", "linear filtering");
}

void writeWord(std::span<std::byte> bytes, std::size_t offset, std::uint32_t word)
{
    for (unsigned i = 0; i < 4; ++i) {
        bytes[offset + i] = static_cast<std::byte>((word >> (i * 8)) & 0xffu);
    }
}

std::size_t padded(std::size_t length)
{
    return (length + 3u) & ~std::size_t{3};
}

std::vector<std::byte> makeGlb(std::string_view json, std::span<const std::byte> bin)
{
    constexpr std::uint32_t magic = 0x46546c67;
    constexpr std::uint32_t jsonType = 0x4e4f534a;
    constexpr std::uint32_t binType = 0x004e4942;
    const auto binHeader = 20 + padded(json.size());
    std::vector<std::byte> glb(binHeader + 8 + padded(bin.size()));
    writeWord(glb, 0, magic);
    writeWord(glb, 4, 2);
    writeWord(glb, 8, static_cast<std::uint32_t>(glb.size()));
    writeWord(glb, 12, static_cast<std::uint32_t>(padded(json.size())));
    writeWord(glb, 16, jsonType);
    auto jsonData = std::span{glb}.subspan(20, padded(json.size()));
    std::ranges::fill(jsonData, std::byte{' '});
    std::ranges::copy(std::as_bytes(std::span{json}), jsonData.begin());
    writeWord(glb, binHeader, static_cast<std::uint32_t>(padded(bin.size())));
    writeWord(glb, binHeader + 4, binType);
    std::ranges::copy(bin, std::span{glb}.subspan(binHeader + 8).begin());
    return glb;
}

void checkGlb(const fs::path& root, const fs::path& folder, const PreparedGltfModel& gltf)
{
    const auto source = folder / L"Тест бинарной модели.glb";
    const auto buffer = folder / "external-uv.bin";
    const auto image = folder / "external.png";
    const auto geometry = std::span{gltf.dependencies()[1].bytes};
    const auto& png = gltf.dependencies()[2].bytes;
    constexpr std::size_t uvOffset = 72;
    const auto uv = geometry.subspan(uvOffset);
    std::vector bin(geometry.begin(), geometry.begin() + uvOffset);
    bin.insert(bin.end(), png.begin(), png.end());
    writeBytes(root / buffer, uv);
    writeBytes(root / image, png);

    std::ostringstream document;
    document << R"({
        "asset":{"version":"2.0"}, "scenes":[{"nodes":[0]}], "nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":0}]}],
        "accessors":[
            {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
            {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"}
        ],
        "bufferViews":[
            {"buffer":0,"byteLength":36},
            {"buffer":0,"byteOffset":36,"byteLength":36},
            {"buffer":1,"byteLength":24},
            {"buffer":0,"byteOffset":72,"byteLength":)" << png.size() << R"(}
        ],
        "buffers":[{"byteLength":)" << bin.size() << R"(},{"byteLength":24,"uri":"external-uv.bin"}],
        "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
        "textures":[{"source":0}],
        "images":[{"mimeType":"image/png","bufferView":3},{"uri":"external.png"}]
    })";
    const auto json = document.str();
    const auto glb = makeGlb(json, bin);
    writeBytes(root / source, glb);
    const auto snapshot = prepareGltfModel(root, source);
    const auto expected = gltf.compileVisual();
    const auto actual = snapshot.compileVisual();
    check(actual.mesh == expected.mesh && actual.materials == expected.materials &&
          actual.textureSources == expected.textureSources,
          "GLB and glTF import did not produce the same model");
    check(kinetik::forge::importGltfMesh(root, source) == expected.mesh, "Geometry-only GLB import changed the mesh");
    const auto files = snapshot.dependencies();
    check(files.size() == 4, "Expected the GLB, external buffer and two image dependencies");
    check(files[0].kind == GltfSourceKind::document && files[0].relativePath == source && files[0].bytes == glb,
          "GLB snapshot did not keep the complete container");
    check(files[1].kind == GltfSourceKind::buffer && files[1].relativePath == buffer &&
          std::ranges::equal(files[1].bytes, uv), "GLB snapshot lost its external buffer");
    check(files[2].kind == GltfSourceKind::image && files[2].relativePath == source && files[2].bytes == png &&
          files[3].kind == GltfSourceKind::image && files[3].relativePath == image && files[3].bytes == png,
          "GLB snapshot lost its embedded or external image bytes");

    auto extraChunk = glb;
    const auto extraHeader = extraChunk.size();
    extraChunk.resize(extraHeader + 12);
    writeWord(extraChunk, 8, static_cast<std::uint32_t>(extraChunk.size()));
    writeWord(extraChunk, extraHeader, 4);
    writeWord(extraChunk, extraHeader + 4, 0x12345678);
    writeBytes(root / source, extraChunk);
    check(prepareGltfModel(root, source).compileMesh() == expected.mesh, "Unknown GLB chunk changed the imported mesh");

    const auto rejectsGlb = [&](std::span<const std::byte> bytes, const char* message) {
        writeBytes(root / source, bytes);
        try {
            static_cast<void>(prepareGltfModel(root, source).compileVisual());
        } catch (const std::runtime_error&) {
            return;
        }
        throw std::runtime_error{message};
    };
    const auto rejectWord = [&](std::size_t offset, std::uint32_t value, const char* message) {
        auto mutated = glb;
        writeWord(mutated, offset, value);
        rejectsGlb(mutated, message);
    };
    const auto binHeader = 20 + padded(json.size());
    rejectsGlb(std::span{glb}.first(10), "Accepted a truncated GLB header");
    rejectWord(0, 0x12345678, "Accepted a bad GLB magic number");
    rejectWord(4, 1, "Accepted an unsupported GLB version");
    rejectWord(8, static_cast<std::uint32_t>(glb.size() - 4), "Accepted an incorrect GLB total length");
    rejectWord(12, 0xfffffffcu, "Accepted a JSON chunk beyond the end of the GLB");
    rejectWord(12, static_cast<std::uint32_t>(padded(json.size()) - 1), "Accepted an unaligned GLB chunk");
    rejectWord(16, 0x004e4942, "Accepted a GLB whose first chunk was not JSON");
    rejectWord(binHeader, static_cast<std::uint32_t>(padded(bin.size()) + 4), "Accepted a truncated BIN chunk");
    rejectWord(binHeader + 4, 0x4e4f534a, "Accepted a GLB without a required BIN chunk");
    auto extraPadding = bin;
    extraPadding.resize(bin.size() + 4);
    rejectsGlb(makeGlb(json, extraPadding), "Accepted a GLB with excess BIN padding");
    if (bin.size() % 4) {
        auto badPadding = glb;
        badPadding.back() = std::byte{1};
        rejectsGlb(badPadding, "Accepted nonzero BIN padding");
    }
    writeWord(extraChunk, extraHeader + 4, 0x4e4f534a);
    rejectsGlb(extraChunk, "Accepted a second JSON chunk");
    writeWord(extraChunk, extraHeader + 4, 0x004e4942);
    rejectsGlb(extraChunk, "Accepted a second BIN chunk");

    const auto rejectJson = [&](std::string_view field, std::string_view replacement, const char* message) {
        auto mutated = json;
        const auto offset = mutated.find(field);
        check(offset != std::string::npos, "Cannot build invalid GLB fixture");
        mutated.replace(offset, field.size(), replacement);
        rejectsGlb(makeGlb(mutated, bin), message);
    };
    rejectJson(R"("byteOffset":72)", R"("byteOffset":76)", "Accepted an embedded image outside the declared buffer");
    rejectJson(R"("byteOffset":72)", R"("byteOffset":72,"target":34962)", "Accepted an image in a vertex view");
    rejectJson(R"("buffer":0,"byteLength":36)", R"("buffer":0,"byteOffset":-1,"byteLength":36)",
               "Accepted a negative buffer view offset");
    rejectJson(R"("bufferView":3)", R"("bufferView":"3")", "Accepted a string GLB image bufferView index");
    rejectJson(R"("bufferView":3)", R"("bufferView":4)", "Accepted an out-of-bounds GLB image bufferView index");
    rejectJson(R"("mimeType":"image/png",)", "", "Accepted an embedded image without a MIME type");
    rejectJson(R"("mimeType":"image/png")", R"("mimeType":17)", "Accepted a non-string GLB image MIME type");
    rejectJson(R"("image/png")", R"("image/jpeg")", "Accepted a PNG image declared as JPEG");
    rejectJson(R"("image/png")", R"("image/webp")", "Accepted an unsupported embedded image MIME type");
    rejectJson(R"("bufferView":3)", R"("bufferView":3,"uri":"external.png")", "Accepted an image with two sources");

    fs::remove(root / buffer);
    fs::remove(root / image);
    const auto retained = snapshot.compileVisual();
    check(snapshot.compileMesh() == expected.mesh && retained.mesh == actual.mesh && retained.materials == actual.materials &&
          retained.textureSources == actual.textureSources && files[0].bytes == glb && files[2].bytes == png,
          "Prepared GLB re-read the changed container or its removed dependencies");
}

enum class Grid { flat, raised, foldedUv };

void checkLods(const fs::path& root, const fs::path& source, const fs::path& buffer, Grid grid)
{
    // Two independent material slots reference the same 16x16 grid.
    const float height = grid == Grid::flat ? 0.f : grid == Grid::raised ? 0.05f : 0.03f;
    std::ofstream data{root / buffer, std::ios::binary};
    const auto put = [&](const auto& values) {
        data.write(reinterpret_cast<const char*>(values.data()), sizeof(values));
    };
    for (unsigned y = 0; y <= 16; ++y) {
        for (unsigned x = 0; x <= 16; ++x) {
            // A flat strip next to raised tiles permits very few medium
            // collapses, but a much larger reduction at the far error bound.
            const auto z = x <= 1 ? 0.f : height * ((x * x + y * y) % 6) / 5.f;
            put(std::array{x / 16.f, y / 16.f, z, 0.f, 0.f, 1.f, x / 16.f, y / 16.f});
        }
    }
    for (std::uint32_t y = 0; y < 16; ++y) {
        for (std::uint32_t x = 0; x < 16; ++x) {
            const auto i = y * 17 + x;
            put(std::array{i, i + 1, i + 18, i, i + 18, i + 17});
        }
    }
    data.close();
    check(data.good(), "Cannot write LOD geometry");
    std::ofstream document{root / source, std::ios::binary};
    document << R"({
        "asset":{"version":"2.0"}, "scenes":[{"nodes":[0]}], "nodes":[{"mesh":0}],
        "meshes":[{"primitives":[
            {"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":3},"indices":2,"material":0},
            {"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":3},"indices":2,"material":1}
        ]}],
        "materials":[{},{"pbrMetallicRoughness":{"metallicFactor":0.25}}],
        "accessors":[
            {"bufferView":0,"componentType":5126,"count":289,"type":"VEC3","min":[0,0,0],"max":[1,1,)" << height << R"(]},
            {"bufferView":0,"byteOffset":12,"componentType":5126,"count":289,"type":"VEC3"},
            {"bufferView":1,"componentType":5125,"count":1536,"type":"SCALAR"},
            {"bufferView":0,"byteOffset":24,"componentType":5126,"count":289,"type":"VEC2"}
        ],
        "bufferViews":[{"buffer":0,"byteLength":9248,"byteStride":32},
                       {"buffer":0,"byteOffset":9248,"byteLength":6144}],
        "buffers":[{"byteLength":15392,"uri":"scene.bin"}]
    })";
    document.close();
    check(document.good(), "Cannot write LOD document");
    const auto snapshot = prepareGltfModel(root, source);
    const auto model = snapshot.compileVisual();
    const auto& mesh = model.mesh;
    check(mesh == snapshot.compileMesh(), "Visual and geometry compilers generated different LODs");
    std::stringstream bytes;
    writeMesh(bytes, mesh);
    check(kinetik::serialization::readMesh(bytes) == mesh, "Generated LODs did not round trip");
    check(mesh.primitives.size() == 2 && mesh.triangleCount() == 1024, "Base grid or materials changed");
    if (grid == Grid::flat) {
        check(mesh.triangleCount(1) <= 512 && mesh.triangleCount(2) <= 256,
              "Grid LODs did not reduce rendered triangles");
    } else if (grid == Grid::raised) {
        check(mesh.triangleCount(1) > 960 && mesh.triangleCount(1) < 1024 && mesh.triangleCount(2) <= 600,
              "A small intermediate reduction blocked the far LOD or used its error at medium distance");
    } else {
        // The far candidate collapses UV triangles even after a bounded retry.
        // Its tiny intermediate level alone is not worth storing.
        check(mesh.indices.size() == 3072 && mesh.triangleCount(2) == 1024,
              "Unsafe far LOD or redundant intermediate indices were retained");
    }
    for (std::size_t slot = 0; slot < mesh.primitives.size(); ++slot) {
        const auto& primitive = mesh.primitives[slot];
        check(primitive.materialSlot == slot && (grid == Grid::foldedUv || primitive.lodIndexCounts[1]),
              "Lost a material or detail level");
        for (unsigned level = 0; level <= 2; ++level) {
            const auto range = primitive.range(level);
            const auto indices = std::span{mesh.indices}.subspan(range.firstIndex, range.indexCount);
            for (auto index : indices) {
                const auto& vertex = mesh.vertices[index];
                check(vertex.texcoord[0] == vertex.position[0] && vertex.texcoord[1] == vertex.position[1],
                      "Grid UV mapping changed across levels");
            }
            float area = 0.f;
            for (std::size_t i = 0; i < indices.size(); i += 3) {
                const auto& a = mesh.vertices[indices[i]].position;
                const auto& b = mesh.vertices[indices[i + 1]].position;
                const auto& c = mesh.vertices[indices[i + 2]].position;
                const float cross = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
                check(cross > 0.f, "Grid triangle changed winding or collapsed");
                area += cross * .5f;
            }
            check(area == 1.f, "LOD changed grid coverage");
        }
    }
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
    check(snapshot.compileVisual().textureSources.size() == 1, "Visual compiler did not use the snapshotted image");
    check(snapshot.dependencies()[2].bytes.front() == std::byte{0x89}, "Snapshot lost the image bytes");
    checkGlb(root, folder, snapshot);

    writeBuffer(root / buffer, geometry);
    rejects(root, source, encodedImage);
    fs::copy_file(argv[1], root / image, fs::copy_options::overwrite_existing);
    rejects(root, source, "Текстура цвета.PNG");
    rejects(root, source, "../../triangle-albedo.png");
    rejects(root, source, "..%2FTriangle.png");
    rejects(root, source, "https://example.com/image.png");
    writeDocument(root / source, encodedImage);
    check(prepareGltfModel(root, source).compileMesh() == expected, "Valid snapshot no longer compiles");
    checkVisualMaterials(root, source, buffer, encodedImage);
    checkLods(root, source, buffer, Grid::flat);
    checkLods(root, source, buffer, Grid::raised);
    checkLods(root, source, buffer, Grid::foldedUv);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
