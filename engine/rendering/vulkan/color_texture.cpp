#include <kinetik/core/file.hpp>
#include <kinetik/rendering/color_texture.hpp>

#include "host_buffer.hpp"

#include <ktx.h>

#include <algorithm>
#include <bit>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace kinetik::rendering {
namespace {

constexpr auto format = vk::Format::eR8G8B8A8Srgb;
constexpr auto usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
constexpr std::uint32_t maxTextureDimension = 4096;
constexpr std::size_t maxTextureFileBytes = 64 * 1024 * 1024;
constexpr std::size_t bytesPerTexel = 4;

void checkKtx(KTX_error_code result, const char* operation)
{
    if (result != KTX_SUCCESS) {
        throw std::runtime_error{std::string{operation} + ": " + ktxErrorString(result)};
    }
}

using KtxTexture = std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)>;

KtxTexture loadTexture(const std::filesystem::path& path)
{
    const auto bytes = core::readBoundedFile(path, 80, maxTextureFileBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read the KTX2 texture within the size limit"};
    }
    ktxTexture2* parsed{};
    checkKtx(ktxTexture2_CreateFromMemory(reinterpret_cast<const ktx_uint8_t*>(bytes->data()), bytes->size(),
                                         KTX_TEXTURE_CREATE_NO_FLAGS, &parsed), "Cannot parse KTX2 texture");
    KtxTexture texture{parsed, ktxTexture2_Destroy};
    const auto& image = *texture;
    if (image.numDimensions != 2 || image.isArray || image.isCubemap || image.numFaces != 1 ||
        image.numLayers != 1 || image.generateMipmaps || image.baseWidth == 0 || image.baseHeight == 0 ||
        std::max(image.baseWidth, image.baseHeight) > maxTextureDimension || image.numLevels == 0 ||
        image.numLevels > std::bit_width(std::max(image.baseWidth, image.baseHeight)) ||
        image.supercompressionScheme != KTX_SS_BASIS_LZ || image.dataSize > bytes->size() ||
        image.orientation.x != KTX_ORIENT_X_RIGHT || image.orientation.y != KTX_ORIENT_Y_DOWN ||
        ktxTexture2_GetColorModel_e(texture.get()) != KHR_DF_MODEL_ETC1S ||
        ktxTexture2_GetTransferFunction_e(texture.get()) != KHR_DF_TRANSFER_SRGB) {
        throw std::runtime_error{"Expected a bounded 2D KTX2 sRGB BasisLZ texture with upper-left origin"};
    }
    {
        // KTX-Software 4.4.2 initializes shared Basis tables on the first transcode.
        static std::mutex basisTranscode;
        const std::lock_guard lock{basisTranscode};
        checkKtx(ktxTexture2_TranscodeBasis(texture.get(), KTX_TTF_RGBA32, 0), "Cannot transcode KTX2 texture");
    }
    if (!image.pData || image.vkFormat != VK_FORMAT_R8G8B8A8_SRGB) {
        throw std::runtime_error{"KTX2 transcoder did not produce RGBA8 sRGB image data"};
    }
    return texture;
}

std::vector<vk::BufferImageCopy> mipCopies(ktxTexture2& source)
{
    std::vector<vk::BufferImageCopy> regions;
    regions.reserve(source.numLevels);
    for (std::uint32_t level = 0; level < source.numLevels; ++level) {
        const auto width = std::max(1u, source.baseWidth >> level);
        const auto height = std::max(1u, source.baseHeight >> level);
        ktx_size_t offset{};
        checkKtx(ktxTexture2_GetImageOffset(&source, level, 0, 0, &offset), "Cannot locate KTX2 mip level");
        if (offset % bytesPerTexel != 0 || offset > source.dataSize ||
            bytesPerTexel * width * height > source.dataSize - offset) {
            throw std::runtime_error{"Transcoded KTX2 mip level is outside the image data"};
        }
        regions.emplace_back(offset, 0, 0, vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, level, 0, 1},
                             vk::Offset3D{}, vk::Extent3D{width, height, 1});
    }
    return regions;
}

} // namespace

ColorTexture::ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                           std::uint32_t queueFamily, const std::filesystem::path& file)
{
    const auto source = loadTexture(file);
    const auto regions = mipCopies(*source);
    const vk::Extent3D extent{source->baseWidth, source->baseHeight, 1};
    const auto mipLevels = source->numLevels;
    constexpr auto sampling = vk::FormatFeatureFlagBits::eSampledImageFilterLinear |
                              vk::FormatFeatureFlagBits::eSampledImage | vk::FormatFeatureFlagBits::eTransferDst;
    if ((adapter.getFormatProperties(format).optimalTilingFeatures & sampling) != sampling ||
        std::max(extent.width, extent.height) > adapter.getProperties().limits.maxImageDimension2D) {
        throw std::runtime_error{"Device does not support the KTX2 sRGB texture parameters"};
    }

    image_ = device.createImageUnique({{}, vk::ImageType::e2D, format, extent, mipLevels, 1,
                                       vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal, usage});
    memory_ = detail::allocateMemory(adapter, device, device.getImageMemoryRequirements(*image_),
                                     vk::MemoryPropertyFlagBits::eDeviceLocal);
    device.bindImageMemory(*image_, *memory_, 0);
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, mipLevels, 0, 1};
    view_ = device.createImageViewUnique({{}, *image_, vk::ImageViewType::e2D, format, {}, range});
    vk::SamplerCreateInfo sampler{};
    sampler.magFilter = vk::Filter::eLinear;
    sampler.minFilter = vk::Filter::eLinear;
    sampler.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler.maxLod = static_cast<float>(mipLevels - 1);
    sampler_ = device.createSamplerUnique(sampler);

    const detail::HostBuffer staging{adapter, device, vk::BufferUsageFlagBits::eTransferSrc,
                                     source->pData, source->dataSize};
    const auto pool = device.createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eTransient, queueFamily});
    const auto buffers = device.allocateCommandBuffersUnique({*pool, vk::CommandBufferLevel::ePrimary, 1});
    const auto commands = *buffers.front();
    const auto completion = device.createFenceUnique({});
    const vk::ImageMemoryBarrier toTransfer{{}, vk::AccessFlagBits::eTransferWrite, vk::ImageLayout::eUndefined,
        vk::ImageLayout::eTransferDstOptimal, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *image_, range};
    const vk::ImageMemoryBarrier toSample{vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eShaderRead,
        vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *image_, range};
    commands.begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    commands.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
                             {}, {}, {}, toTransfer);
    commands.copyBufferToImage(*staging.buffer, *image_, vk::ImageLayout::eTransferDstOptimal, regions);
    commands.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader,
                             {}, {}, {}, toSample);
    commands.end();
    vk::SubmitInfo submit{};
    submit.setCommandBuffers(commands);
    queue.submit(submit, *completion);
    if (device.waitForFences(*completion, true, std::numeric_limits<std::uint64_t>::max()) != vk::Result::eSuccess) {
        throw std::runtime_error{"KTX2 texture upload did not complete"};
    }
}

} // namespace kinetik::rendering
