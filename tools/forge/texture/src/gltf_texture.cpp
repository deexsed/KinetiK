#include <kinetik/forge/gltf_texture.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <ktx.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace kinetik::forge {
namespace {

using Microsoft::WRL::ComPtr;
using serialization::TextureRole;
using Pixel = std::array<std::uint8_t, 4>;
static_assert(sizeof(Pixel) == 4);

struct Image {
    std::uint32_t width;
    std::uint32_t height;
    std::vector<Pixel> pixels;
};

void checkWic(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        throw std::runtime_error{std::string{operation} + " (HRESULT " + std::to_string(result) + ")"};
    }
}

class ComApartment final {
public:
    ComApartment() : status_{CoInitializeEx(nullptr, COINIT_MULTITHREADED)}
    {
        if (status_ != RPC_E_CHANGED_MODE) {
            checkWic(status_, "Cannot initialize COM for texture decoding");
        }
    }

    ~ComApartment()
    {
        if (SUCCEEDED(status_)) {
            CoUninitialize();
        }
    }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    HRESULT status_;
};

void checkKtx(KTX_error_code result, const char* operation)
{
    if (result != KTX_SUCCESS) {
        throw std::runtime_error{std::string{operation} + ": " + ktxErrorString(result)};
    }
}

const GUID& imageContainer(std::span<const std::byte> source)
{
    constexpr std::array<std::uint8_t, 8> png{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    constexpr std::array<std::uint8_t, 3> jpeg{0xff, 0xd8, 0xff};
    if (source.size() >= png.size() && std::ranges::equal(source.first(png.size()), std::as_bytes(std::span{png}))) {
        return GUID_ContainerFormatPng;
    }
    if (source.size() >= jpeg.size() && std::ranges::equal(source.first(jpeg.size()), std::as_bytes(std::span{jpeg}))) {
        return GUID_ContainerFormatJpeg;
    }
    throw std::runtime_error{"glTF texture source must be PNG or JPEG"};
}

Image readImage(std::span<const std::byte> source, bool decodePixels)
{
    if (source.empty() || source.size() > maxGltfTextureSourceBytes) {
        throw std::runtime_error{"glTF texture source size is outside the supported range"};
    }
    const auto& container = imageContainer(source);
    const ComApartment apartment;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(source.data()), static_cast<UINT>(source.size())));
    if (!stream) {
        throw std::runtime_error{"Cannot create an in-memory texture source stream"};
    }
    ComPtr<IWICImagingFactory> factory;
    checkWic(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(factory.GetAddressOf())), "Cannot create WIC factory");
    ComPtr<IWICBitmapDecoder> decoder;
    checkWic(factory->CreateDecoder(container, &GUID_VendorMicrosoft, decoder.GetAddressOf()),
             "Cannot create PNG/JPEG decoder");
    checkWic(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand), "Cannot parse texture source");
    UINT frameCount{};
    checkWic(decoder->GetFrameCount(&frameCount), "Cannot read texture frame count");
    if (frameCount != 1) {
        throw std::runtime_error{"glTF texture source must contain exactly one frame"};
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    checkWic(decoder->GetFrame(0, frame.GetAddressOf()), "Cannot read texture frame");
    UINT width{};
    UINT height{};
    checkWic(frame->GetSize(&width, &height), "Cannot read texture dimensions");
    if (width == 0 || height == 0 || width > maxGltfTextureDimension || height > maxGltfTextureDimension) {
        throw std::runtime_error{"glTF texture dimensions are outside the supported range"};
    }
    if (!decodePixels) {
        return {width, height, {}};
    }
    Image image{width, height, std::vector<Pixel>(static_cast<std::size_t>(width) * height)};
    ComPtr<IWICFormatConverter> converter;
    checkWic(factory->CreateFormatConverter(converter.GetAddressOf()), "Cannot create RGBA8 converter");
    // glTF assigns transfer and color interpretation by texture role.
    checkWic(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                   0.0, WICBitmapPaletteTypeCustom), "Cannot convert texture to RGBA8");
    checkWic(converter->CopyPixels(nullptr, static_cast<UINT>(width * sizeof(Pixel)),
                                  static_cast<UINT>(image.pixels.size() * sizeof(Pixel)),
                                  reinterpret_cast<BYTE*>(image.pixels.data())), "Cannot decode texture pixels");
    return image;
}

const std::array<double, 256>& srgbToLinear()
{
    static const auto values = [] {
        std::array<double, 256> result{};
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto value = static_cast<double>(i) / 255.0;
            result[i] = value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        }
        return result;
    }();
    return values;
}

double linearToSrgb(double value)
{
    return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
}

std::uint8_t quantize(double value)
{
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
}

// Coordinates use units of 1/destinationSize source texels. A fractional
// footprint keeps both edges of odd-sized images in the mip pyramid.
struct FilterFootprint {
    std::uint32_t begin;
    std::uint32_t end;
    std::uint32_t destinationSize;

    std::uint32_t first() const { return begin / destinationSize; }
    std::uint32_t afterLast() const { return (end + destinationSize - 1) / destinationSize; }
    std::uint32_t weight(std::uint32_t index) const
    {
        return std::min(end, (index + 1) * destinationSize) - std::max(begin, index * destinationSize);
    }
};

Image downsample(const Image& source, TextureRole role)
{
    const auto width = std::max(1u, source.width / 2);
    const auto height = std::max(1u, source.height / 2);
    Image mip{width, height, std::vector<Pixel>(static_cast<std::size_t>(width) * height)};
    const auto& linear = srgbToLinear();
    const bool color = serialization::isColorTexture(role);
    const auto area = static_cast<double>(source.width) * source.height;
    for (std::uint32_t y = 0; y < height; ++y) {
        const FilterFootprint vertical{y * source.height, (y + 1) * source.height, height};
        for (std::uint32_t x = 0; x < width; ++x) {
            const FilterFootprint horizontal{x * source.width, (x + 1) * source.width, width};
            std::array<double, 4> average{};
            for (auto sy = vertical.first(); sy < vertical.afterLast(); ++sy) {
                for (auto sx = horizontal.first(); sx < horizontal.afterLast(); ++sx) {
                    const auto& pixel = source.pixels[static_cast<std::size_t>(sy) * source.width + sx];
                    const auto weight = static_cast<double>(vertical.weight(sy) * horizontal.weight(sx));
                    for (std::size_t channel = 0; channel < pixel.size(); ++channel) {
                        const auto value = color && channel < 3 ? linear[pixel[channel]] : pixel[channel] / 255.0;
                        average[channel] += value * weight;
                    }
                }
            }
            for (auto& channel : average) {
                channel /= area;
            }
            if (role == TextureRole::normal) {
                const std::array normal{2.0 * average[0] - 1.0, 2.0 * average[1] - 1.0, 2.0 * average[2] - 1.0};
                const auto length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                for (std::size_t channel = 0; channel < normal.size(); ++channel) {
                    average[channel] = length > 1e-12 ? (normal[channel] / length + 1.0) * 0.5 : (channel == 2 ? 1.0 : 0.5);
                }
            } else if (color) {
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    average[channel] = linearToSrgb(average[channel]);
                }
            }
            auto& destination = mip.pixels[static_cast<std::size_t>(y) * width + x];
            std::ranges::transform(average, destination.begin(), quantize);
        }
    }
    return mip;
}

std::vector<std::byte> encodeImage(Image image, TextureRole role)
{
    const bool color = serialization::isColorTexture(role);
    ktxTextureCreateInfo info{};
    info.vkFormat = color ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    info.baseWidth = image.width;
    info.baseHeight = image.height;
    info.baseDepth = 1;
    info.numDimensions = 2;
    info.numLevels = static_cast<ktx_uint32_t>(std::bit_width(std::max(image.width, image.height)));
    info.numLayers = 1;
    info.numFaces = 1;
    ktxTexture2* created{};
    checkKtx(ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &created), "Cannot create KTX2 texture");
    const std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)> texture{created, ktxTexture2_Destroy};
    checkKtx(ktxTexture2_SetPrimaries(texture.get(), color ? KHR_DF_PRIMARIES_BT709 : KHR_DF_PRIMARIES_UNSPECIFIED),
             "Cannot set KTX2 color primaries");
    constexpr char orientation[] = "rd";
    checkKtx(ktxHashList_AddKVPair(&texture->kvDataHead, KTX_ORIENTATION_KEY, sizeof(orientation), orientation),
             "Cannot set KTX2 texture orientation");
    for (ktx_uint32_t level = 0; level < info.numLevels; ++level) {
        checkKtx(ktxTexture_SetImageFromMemory(ktxTexture(texture.get()), level, 0, 0,
                  reinterpret_cast<const ktx_uint8_t*>(image.pixels.data()), image.pixels.size() * sizeof(Pixel)),
                 "Cannot store KTX2 mip level");
        if (level + 1 != info.numLevels) {
            image = downsample(image, role);
        }
    }
    ktxBasisParams params{};
    params.structSize = sizeof(params);
    params.threadCount = 1;
    params.uastc = color ? KTX_FALSE : KTX_TRUE;
    params.compressionLevel = KTX_ETC1S_DEFAULT_COMPRESSION_LEVEL;
    params.uastcFlags = KTX_PACK_UASTC_LEVEL_DEFAULT;
    // KTX's normalMap option swizzles RGB. The runtime samples preserved XYZ.
    {
        // libktx 4.4.2 lazily initializes the Basis encoder on the first call.
        static std::mutex basisEncoder;
        const std::lock_guard lock{basisEncoder};
        checkKtx(ktxTexture2_CompressBasisEx(texture.get(), &params), "Cannot encode KTX2 Basis texture");
    }

    ktx_uint8_t* allocation{};
    ktx_size_t size{};
    const auto written = ktxTexture2_WriteToMemory(texture.get(), &allocation, &size);
    const std::unique_ptr<ktx_uint8_t, decltype(&std::free)> bytes{allocation, std::free};
    checkKtx(written, "Cannot serialize KTX2 texture");
    if (!bytes || size == 0 || size > serialization::maxMeshTextureFileBytes) {
        throw std::runtime_error{"Compiled KTX2 texture size is outside the supported range"};
    }
    const auto* first = reinterpret_cast<const std::byte*>(bytes.get());
    return {first, first + size};
}

} // namespace

std::vector<std::byte> compileGltfTexture(std::span<const std::byte> source, TextureRole role)
{
    if (!serialization::isColorTexture(role) && role != TextureRole::metallicRoughness &&
        role != TextureRole::normal && role != TextureRole::occlusion) {
        throw std::runtime_error{"Unknown glTF texture role"};
    }
    return encodeImage(readImage(source, true), role);
}

std::array<unsigned, 2> gltfTextureExtent(std::span<const std::byte> source)
{
    const auto image = readImage(source, false);
    return {image.width, image.height};
}

std::vector<std::byte> compileGltfOrm(std::span<const std::byte> metallicRoughness, std::span<const std::byte> occlusion)
{
    auto image = readImage(metallicRoughness, true);
    if (metallicRoughness.data() != occlusion.data() || metallicRoughness.size() != occlusion.size()) {
        const auto ao = readImage(occlusion, true);
        if (image.width != ao.width || image.height != ao.height) {
            throw std::runtime_error{"ORM textures must have equal dimensions"};
        }
        for (std::size_t i = 0; i < image.pixels.size(); ++i) {
            image.pixels[i][0] = ao.pixels[i][0];
        }
    }
    return encodeImage(std::move(image), TextureRole::metallicRoughness);
}

} // namespace kinetik::forge
