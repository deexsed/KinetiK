#include <kinetik/forge/gltf_texture.hpp>
#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_visual.hpp>
#include <nlohmann/json.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <ktx.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using kinetik::forge::compileGltfTexture;
using kinetik::serialization::TextureRole;
using Microsoft::WRL::ComPtr;
using Pixel = std::array<std::uint8_t, 4>;

void require(bool condition, std::string_view message)
{
    if (!condition) {
        throw std::runtime_error{std::string{message}};
    }
}

struct Apartment {
    Apartment() { require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "Cannot initialize WIC fixture"); }
    ~Apartment() { CoUninitialize(); }
};

std::vector<std::byte> sourceImage(bool jpeg, std::uint32_t width, std::uint32_t height,
                                   const auto& pixelAt)
{
    const std::size_t channels = jpeg ? 3 : 4;
    std::vector<BYTE> bytes(static_cast<std::size_t>(width) * height * channels);
    auto destination = bytes.begin();
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto [r, g, b, a] = pixelAt(x, y);
            *destination++ = b;
            *destination++ = g;
            *destination++ = r;
            if (!jpeg) {
                *destination++ = a;
            }
        }
    }
    ComPtr<IStream> stream;
    require(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf())), "Cannot create WIC fixture stream");
    ComPtr<IWICImagingFactory> factory;
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(factory.GetAddressOf()))), "Cannot create WIC fixture factory");
    ComPtr<IWICBitmapEncoder> encoder;
    require(SUCCEEDED(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr,
                                            encoder.GetAddressOf())), "Cannot create WIC fixture encoder");
    require(SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)), "Cannot initialize WIC fixture stream");
    ComPtr<IWICBitmapFrameEncode> frame;
    require(SUCCEEDED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)), "Cannot create WIC fixture frame");
    require(SUCCEEDED(frame->Initialize(nullptr)), "Cannot initialize WIC fixture frame");
    require(SUCCEEDED(frame->SetSize(width, height)), "Cannot set WIC fixture dimensions");
    const auto expected = jpeg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    auto format = expected;
    require(SUCCEEDED(frame->SetPixelFormat(&format)) && IsEqualGUID(format, expected), "Unexpected WIC fixture format");
    require(SUCCEEDED(frame->WritePixels(height, static_cast<UINT>(width * channels), static_cast<UINT>(bytes.size()),
                                         bytes.data())), "Cannot write WIC fixture pixels");
    require(SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()), "Cannot commit WIC fixture image");
    STATSTG info{};
    require(SUCCEEDED(stream->Stat(&info, STATFLAG_NONAME)) && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)),
            "Cannot locate WIC fixture stream bytes");
    std::vector<std::byte> result(static_cast<std::size_t>(info.cbSize.QuadPart));
    ULONG count{};
    require(SUCCEEDED(stream->Read(result.data(), static_cast<ULONG>(result.size()), &count)) && count == result.size(),
            "Cannot read WIC fixture stream bytes");
    return result;
}

Pixel finalMip(const std::vector<std::byte>& encoded, unsigned width, unsigned height, bool color)
{
    ktxTexture2* parsed{};
    require(ktxTexture2_CreateFromMemory(reinterpret_cast<const ktx_uint8_t*>(encoded.data()), encoded.size(),
                KTX_TEXTURE_CREATE_NO_FLAGS, &parsed) == KTX_SUCCESS, "Compiled file is not KTX2");
    const std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)> texture{parsed, ktxTexture2_Destroy};
    require(texture->numDimensions == 2 && texture->baseWidth == width && texture->baseHeight == height &&
                texture->numLevels == static_cast<std::uint32_t>(std::bit_width(std::max(width, height))) &&
                texture->orientation.x == KTX_ORIENT_X_RIGHT && texture->orientation.y == KTX_ORIENT_Y_DOWN,
            "Compiled KTX2 has invalid dimensions, mip count or orientation");
    require(ktxTexture2_GetTransferFunction_e(texture.get()) == (color ? KHR_DF_TRANSFER_SRGB : KHR_DF_TRANSFER_LINEAR) &&
                ktxTexture2_GetColorModel_e(texture.get()) == (color ? KHR_DF_MODEL_ETC1S : KHR_DF_MODEL_UASTC) &&
                texture->supercompressionScheme == (color ? KTX_SS_BASIS_LZ : KTX_SS_NONE),
            "Compiled KTX2 transfer or Basis model is wrong for the role");
    require(ktxTexture2_TranscodeBasis(texture.get(), KTX_TTF_RGBA32, 0) == KTX_SUCCESS &&
                texture->vkFormat == static_cast<std::uint32_t>(color ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM),
            "Compiled KTX2 cannot be transcoded to the correct Vulkan format");
    ktx_size_t offset{};
    require(ktxTexture2_GetImageOffset(texture.get(), texture->numLevels - 1, 0, 0, &offset) == KTX_SUCCESS &&
                texture->dataSize >= sizeof(Pixel) && offset <= texture->dataSize - sizeof(Pixel),
            "Cannot locate the last mip texel");
    return {texture->pData[offset], texture->pData[offset + 1], texture->pData[offset + 2], texture->pData[offset + 3]};
}

void rejects(const auto& operation)
{
    try {
        operation();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"Texture compiler accepted invalid input"};
}

void checkOrm(const std::filesystem::path& fixture, const std::filesystem::path& root)
{
    using Json = nlohmann::json;
    kinetik::forge::GltfTextureCache cache;
    std::filesystem::create_directories(root);
    const auto write = [&](const char* file, unsigned edge, Pixel color) {
        const auto bytes = sourceImage(false, edge, edge, [=](auto, auto) { return color; });
        std::ofstream out{root / file, std::ios::binary};
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        require(out.good(), "Failed to write ORM fixture");
    };
    write("mr.png", 4, {240, 100, 180, 255});
    write("ao.png", 4, {32, 255, 0, 255});
    write("small.png", 2, {70, 0, 255, 255});
    auto scene = Json::parse(std::ifstream{fixture});
    scene["images"] = Json::parse(R"([{"uri":"mr.png"},{"uri":"ao.png"},{"uri":"small.png"}])");
    scene["textures"] = Json::parse(R"([{"source":0},{"source":1},{"source":2}])");
    auto& primitives = scene.at("meshes").at(0).at("primitives");
    const auto original = primitives.at(0);
    const auto build = [&](std::initializer_list<int> indices) {
        primitives.clear();
        auto& materials = scene["materials"];
        materials = Json::array();
        for (const auto ao : indices) {
            auto primitive = original;
            primitive["material"] = materials.size();
            primitives.push_back(primitive);
            Json material;
            material["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"] = 0;
            if (ao >= 0) material["occlusionTexture"]["index"] = ao;
            materials.push_back(material);
        }
        std::ofstream out{root / "orm.gltf", std::ios::binary};
        out << scene;
        out.close();
        require(out.good(), "Failed to write ORM scene");
        return kinetik::forge::compileGltfVisual(kinetik::forge::prepareGltfModel(root, "orm.gltf"), cache);
    };
    constexpr auto mr = static_cast<std::size_t>(TextureRole::metallicRoughness);
    constexpr auto ao = static_cast<std::size_t>(TextureRole::occlusion);
    const auto packed = build({1, -1, 1});
    require(packed.textures.size() == 1 && packed.materials.size() == 3 &&
                packed.materials[0].occlusionStrength == 1 && packed.materials[1].occlusionStrength == 0 &&
                std::ranges::all_of(packed.materials, [](const auto& m) { return m.textures[mr] == 0 && !m.textures[ao]; }),
            "Compatible masks were not packed into one shared ORM texture");
    const auto pixel = finalMip(packed.textures[0].bytes, 4, 4, false);
    require(pixel[0] > 22 && pixel[0] < 42 && pixel[1] > 90 && pixel[1] < 110 &&
                pixel[2] > 170 && pixel[2] < 190, "Linear ORM lost R, G or B during KTX2 compression");
    const auto separate = build({2, 1});
    require(cache.encodes() == 2 && cache.hits() == 1, "Different models re-encoded the same ORM inputs");
    require(separate.textures.size() == 2 && separate.materials.at(0).textures[ao] == 1 &&
                !separate.materials.at(1).textures[ao] && separate.textures[0].bytes == packed.textures[0].bytes &&
                separate.textures[1].role == TextureRole::occlusion &&
                finalMip(separate.textures[1].bytes, 2, 2, false)[0] > 60,
            "Different AO resolution was lost or resampled");
    const auto shared = build({1, 0});
    require(shared.textures.size() == 2 && shared.materials.at(0).textures[ao] == 1 &&
                !shared.materials.at(1).textures[ao] && finalMip(shared.textures[0].bytes, 4, 4, false)[0] > 230 &&
                finalMip(shared.textures[1].bytes, 4, 4, false)[0] < 42,
            "One material overwrote a different material's authored ORM");
    write("ao.png", 4, {140, 255, 0, 255});
    const auto changedAo = build({1});
    require(cache.encodes() == 5 && finalMip(changedAo.textures.at(0).bytes, 4, 4, false)[0] > 130,
            "Replacing AO retained stale packed occlusion");
    write("mr.png", 4, {240, 200, 180, 255});
    const auto changedMr = build({1});
    require(cache.encodes() == 6 && finalMip(changedMr.textures.at(0).bytes, 4, 4, false)[1] > 190,
            "Replacing metallic/roughness retained stale packed roughness");
    const auto standalone = build({-1});
    require(cache.encodes() == 7 && finalMip(standalone.textures.at(0).bytes, 4, 4, false)[0] > 230,
            "Metallic/roughness without AO reused a paired result");
}

void checkTextureCache(const std::vector<std::byte>& source, const std::vector<std::byte>& expected)
{
    using kinetik::forge::GltfTextureCache;
    constexpr auto color = TextureRole::baseColor;
    constexpr auto emission = TextureRole::emissive;
    GltfTextureCache cache{2};
    auto input = source;
    auto output = cache.compile(input, color);
    input[0] ^= std::byte{1};
    output[0] ^= std::byte{1};
    rejects([&] { static_cast<void>(cache.compile(input, color)); });
    rejects([&] { static_cast<void>(cache.compile(source, color, source)); });
    rejects([&] { static_cast<void>(cache.compile(source, TextureRole::metallicRoughness, std::span<const std::byte>{})); });
    require(cache.compile(source, color) == expected && cache.hits() == 1 && cache.encodes() == 1,
            "Texture cache borrowed mutable bytes or retained an invalid result");
    static_cast<void>(cache.compile(source, emission));
    require(cache.encodes() == 2 && cache.hits() == 1, "A texture was reused under a different role");
    static_cast<void>(cache.compile(source, color));
    static_cast<void>(cache.compile(source, TextureRole::occlusion));
    require(cache.compile(source, color) == expected && cache.hits() == 3 && cache.encodes() == 3,
            "Entry limit evicted the most recently used texture");
    static_cast<void>(cache.compile(source, emission));
    require(cache.encodes() == 4, "Entry limit did not evict the oldest texture");

    GltfTextureCache bounded{8, source.size() + expected.size()};
    static_cast<void>(bounded.compile(source, color));
    static_cast<void>(bounded.compile(source, color));
    static_cast<void>(bounded.compile(source, emission));
    static_cast<void>(bounded.compile(source, color));
    require(bounded.hits() == 1 && bounded.encodes() == 3, "Texture byte budget did not evict an older entry");
    GltfTextureCache undersized{8, expected.size()};
    static_cast<void>(undersized.compile(source, color));
    require(undersized.compile(source, color) == expected && undersized.encodes() == 2 && undersized.hits() == 0,
            "Source bytes were omitted from the budget or oversized textures were dropped");
}

} // namespace

int wmain(int argc, wchar_t** argv) try
{
    const Apartment apartment;
    require(argc == 3, "Expected a mesh fixture and scratch directory");
    checkOrm(argv[1], argv[2]);
    const auto checker = sourceImage(false, 4, 4, [](auto x, auto y) {
        const auto sample = static_cast<std::uint8_t>((x + y) % 2 == 0 ? 0 : 255);
        return Pixel{sample, sample, sample, sample};
    });
    const auto encodedColor = compileGltfTexture(checker, TextureRole::baseColor);
    checkTextureCache(checker, encodedColor);
    require(encodedColor == compileGltfTexture(checker, TextureRole::baseColor), "KTX2 output is not deterministic");
    const auto color = finalMip(encodedColor, 4, 4, true);
    const auto linear = finalMip(compileGltfTexture(checker, TextureRole::metallicRoughness), 4, 4, false);
    require(color[0] > 170 && color[0] < 205 && color[3] > 110 && color[3] < 145 &&
                linear[0] > 110 && linear[0] < 145,
            "Color and linear mip filters did not produce the expected averages");

    const auto normals = sourceImage(false, 4, 4, [](auto x, auto y) {
        return (x + y) % 2 == 0 ? Pixel{255, 128, 128, 255} : Pixel{128, 128, 255, 255};
    });
    const auto normal = finalMip(compileGltfTexture(normals, TextureRole::normal), 4, 4, false);
    require(normal[0] > 205 && normal[0] < 230 && normal[1] > 115 && normal[1] < 140 &&
                normal[2] > 205 && normal[2] < 230, "Normal mip did not preserve and renormalize XYZ");

    const auto odd = sourceImage(false, 3, 5, [](auto x, auto) {
        return Pixel{static_cast<std::uint8_t>(x == 2 ? 255 : 0), 0, 0, 255};
    });
    const auto edge = finalMip(compileGltfTexture(odd, TextureRole::metallicRoughness), 3, 5, false);
    require(edge[0] > 70 && edge[0] < 100, "Odd-sized mip lost the outer column");

    const auto jpeg = sourceImage(true, 8, 8, [](auto, auto) { return Pixel{240, 144, 60, 255}; });
    const auto emission = finalMip(compileGltfTexture(jpeg, TextureRole::emissive), 8, 8, true);
    require(emission[0] > 220 && emission[1] > 125 && emission[1] < 165 && emission[2] < 80 && emission[3] == 255,
            "JPEG emissive texture lost its color");

    rejects([] { static_cast<void>(compileGltfTexture({}, TextureRole::baseColor)); });
    rejects([&] { static_cast<void>(compileGltfTexture(std::span{checker}.first(8), TextureRole::baseColor)); });
    rejects([&] { static_cast<void>(compileGltfTexture(checker, static_cast<TextureRole>(255))); });
    const auto tooWide = sourceImage(false, static_cast<std::uint32_t>(kinetik::forge::maxGltfTextureDimension) + 1,
                                     1, [](auto, auto) { return Pixel{0, 0, 0, 255}; });
    rejects([&] { static_cast<void>(compileGltfTexture(tooWide, TextureRole::baseColor)); });
    std::cout << "PNG/JPEG decoding and role-aware Basis mip compilation passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
