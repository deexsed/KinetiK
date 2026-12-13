#include <kinetik/core/file.hpp>
#include <kinetik/rendering/color_texture.hpp>
#include <kinetik/serialization/mesh_material.hpp>

#include "host_buffer.hpp"

#include <ktx.h>

#include <algorithm>
#include <bit>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kinetik::rendering {
namespace {

constexpr auto usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled;
constexpr std::uint32_t maxTextureDimension = 4096;
constexpr std::size_t minTextureFileBytes = 80;
constexpr std::size_t bytesPerTexel = 4;

void checkKtx(KTX_error_code result, const char* operation)
{
    if (result != KTX_SUCCESS) {
        throw std::runtime_error{std::string{operation} + ": " + ktxErrorString(result)};
    }
}

using KtxTexture = std::unique_ptr<ktxTexture2, decltype(&ktxTexture2_Destroy)>;

std::vector<std::byte> readTextureBytes(const std::filesystem::path& path)
{
    auto bytes = core::readBoundedFile(path, minTextureFileBytes, serialization::maxMeshTextureFileBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read the KTX2 texture within the size limit"};
    }
    return std::move(*bytes);
}

vk::Extent3D mipExtent(vk::Extent2D base, std::uint32_t level)
{
    return {std::max(1u, base.width >> level), std::max(1u, base.height >> level), 1};
}

std::size_t uastcImageBytes(const ktxTexture2& image)
{
    constexpr std::size_t blockWidth = 4;
    constexpr std::size_t blockBytes = 16;
    std::size_t bytes = 0;
    for (std::uint32_t level = 0; level < image.numLevels; ++level) {
        const auto extent = mipExtent({image.baseWidth, image.baseHeight}, level);
        const auto blocksWide = (extent.width + blockWidth - 1) / blockWidth;
        const auto blocksHigh = (extent.height + blockWidth - 1) / blockWidth;
        bytes += blocksWide * blocksHigh * blockBytes;
    }
    return bytes;
}

void validateTransfer(ktxTexture2& image, TextureTransfer transfer)
{
    const auto model = ktxTexture2_GetColorModel_e(&image);
    const auto function = ktxTexture2_GetTransferFunction_e(&image);
    switch (transfer) {
    case TextureTransfer::srgb:
        if (model != KHR_DF_MODEL_ETC1S || function != KHR_DF_TRANSFER_SRGB ||
            image.supercompressionScheme != KTX_SS_BASIS_LZ) {
            throw std::runtime_error{"Expected KTX2 with sRGB DFD and ETC1S BasisLZ"};
        }
        return;
    case TextureTransfer::linear:
        if (model != KHR_DF_MODEL_UASTC || function != KHR_DF_TRANSFER_LINEAR ||
            (image.supercompressionScheme != KTX_SS_NONE && image.supercompressionScheme != KTX_SS_ZSTD) ||
            ktxTexture_GetDataSizeUncompressed(ktxTexture(&image)) != uastcImageBytes(image)) {
            throw std::runtime_error{"Expected KTX2 with linear DFD and UASTC data"};
        }
        return;
    }
    throw std::runtime_error{"Unknown KTX2 texture transfer"};
}

KtxTexture loadTexture(std::span<const std::byte> bytes, TextureTransfer transfer, std::size_t decodedByteBudget)
{
    if (bytes.size() < minTextureFileBytes || bytes.size() > serialization::maxMeshTextureFileBytes) {
        throw std::runtime_error{"KTX2 texture file size is outside the supported range"};
    }
    ktxTexture2* parsed{};
    checkKtx(ktxTexture2_CreateFromMemory(reinterpret_cast<const ktx_uint8_t*>(bytes.data()), bytes.size(),
                                         KTX_TEXTURE_CREATE_NO_FLAGS, &parsed), "Cannot parse KTX2 texture");
    KtxTexture texture{parsed, ktxTexture2_Destroy};
    auto& image = *texture;
    if (image.numDimensions != 2 || image.isArray || image.isCubemap || image.numFaces != 1 ||
        image.numLayers != 1 || image.generateMipmaps || image.baseWidth == 0 || image.baseHeight == 0 ||
        std::max(image.baseWidth, image.baseHeight) > maxTextureDimension || image.numLevels == 0 ||
        image.numLevels > static_cast<std::uint32_t>(std::bit_width(std::max(image.baseWidth, image.baseHeight))) ||
        image.dataSize > bytes.size() || image.vkFormat != VK_FORMAT_UNDEFINED ||
        image.orientation.x != KTX_ORIENT_X_RIGHT || image.orientation.y != KTX_ORIENT_Y_DOWN) {
        throw std::runtime_error{"Expected a bounded 2D compressed KTX2 texture with upper-left origin"};
    }
    validateTransfer(image, transfer);
    std::size_t decodedBytes = 0;
    for (std::uint32_t level = 0; level < image.numLevels; ++level) {
        const auto extent = mipExtent({image.baseWidth, image.baseHeight}, level);
        decodedBytes += bytesPerTexel * extent.width * extent.height;
    }
    if (decodedBytes > decodedByteBudget) {
        throw std::runtime_error{"Decoded KTX2 texture exceeds the scene texture byte budget"};
    }
    {
        // KTX-Software 4.4.2 initializes shared Basis tables on the first transcode.
        static std::mutex basisTranscode;
        const std::lock_guard lock{basisTranscode};
        checkKtx(ktxTexture2_TranscodeBasis(texture.get(), KTX_TTF_RGBA32, 0), "Cannot transcode KTX2 texture");
    }
    const std::uint32_t expectedFormat = transfer == TextureTransfer::srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (!image.pData || image.vkFormat != expectedFormat || image.dataSize != decodedBytes) {
        throw std::runtime_error{"KTX2 transcoder did not produce RGBA8 image data with the expected transfer"};
    }
    return texture;
}

} // namespace

detail::TextureMipUpload detail::planTextureUpload(vk::Extent2D base, std::span<const std::size_t> offsets,
                                                   std::size_t decodedBytes, std::uint32_t maxTextureEdge)
{
    const auto longest = std::max(base.width, base.height);
    if (!base.width || !base.height || longest > maxTextureDimension || offsets.empty() ||
        offsets.size() > static_cast<std::size_t>(std::bit_width(longest)) || !maxTextureEdge) {
        throw std::invalid_argument{"Invalid KTX2 mip dimensions, count or texture quality limit"};
    }
    TextureMipUpload plan;
    plan.regions.reserve(offsets.size());
    // libktx stores transcoded RGBA8 levels contiguously, smallest first.
    // Removing the largest levels leaves a prefix with unchanged byte offsets.
    auto end = decodedBytes;
    for (std::uint32_t level = 0; level < offsets.size(); ++level) {
        const auto extent = mipExtent(base, level);
        const auto size = bytesPerTexel * extent.width * extent.height;
        if (size > end || offsets[level] != end - size) {
            throw std::runtime_error{"Invalid transcoded KTX2 mip layout"};
        }
        end = offsets[level];
        if (std::max(extent.width, extent.height) <= maxTextureEdge) {
            const auto destination = static_cast<std::uint32_t>(plan.regions.size());
            plan.regions.emplace_back(end, 0, 0,
                vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, destination, 0, 1}, vk::Offset3D{}, extent);
            plan.stagingBytes += size;
        }
    }
    if (end != 0 || plan.regions.empty()) {
        throw std::runtime_error{"KTX2 has no valid mip chain for the requested texture quality"};
    }
    return plan;
}

ColorTexture::ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                           std::uint32_t queueFamily, const std::filesystem::path& file)
    : ColorTexture(adapter, device, queue, queueFamily, readTextureBytes(file), TextureTransfer::srgb)
{}

ColorTexture::ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                           std::uint32_t queueFamily, std::span<const std::byte> bytes, TextureTransfer transfer,
                           std::size_t decodedByteBudget, std::uint32_t maxTextureEdge,
                           detail::SceneMemoryBudget* budget)
{
    const auto source = loadTexture(bytes, transfer, decodedByteBudget);
    const auto format = static_cast<vk::Format>(source->vkFormat);
    std::array<ktx_size_t, std::bit_width(maxTextureDimension)> offsets{};
    for (std::uint32_t level = 0; level < source->numLevels; ++level) {
        checkKtx(ktxTexture2_GetImageOffset(source.get(), level, 0, 0, &offsets[level]), "Cannot locate KTX2 mip level");
    }
    const auto plan = detail::planTextureUpload({source->baseWidth, source->baseHeight},
        std::span{offsets}.first(source->numLevels), source->dataSize, maxTextureEdge);
    decodedBytes_ = source->dataSize;
    upload(adapter, device, queue, queueFamily, format, plan.regions.front().imageExtent, plan.regions,
           std::as_bytes(std::span{source->pData, plan.stagingBytes}), budget);
}

ColorTexture::ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                           std::uint32_t queueFamily, const std::array<std::byte, 4>& texel)
{
    const vk::Extent3D extent{1, 1, 1};
    const vk::BufferImageCopy region{0, 0, 0, {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, {}, extent};
    decodedBytes_ = texel.size();
    upload(adapter, device, queue, queueFamily, vk::Format::eR8G8B8A8Unorm, extent, {&region, 1}, texel);
}

void ColorTexture::upload(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue, std::uint32_t queueFamily,
                          vk::Format format, vk::Extent3D extent, std::span<const vk::BufferImageCopy> regions,
                          std::span<const std::byte> bytes, detail::SceneMemoryBudget* budget)
{
    const auto mipLevels = static_cast<std::uint32_t>(regions.size());
    constexpr auto sampling = vk::FormatFeatureFlagBits::eSampledImageFilterLinear |
                              vk::FormatFeatureFlagBits::eSampledImage | vk::FormatFeatureFlagBits::eTransferDst;
    if ((adapter.getFormatProperties(format).optimalTilingFeatures & sampling) != sampling ||
        std::max(extent.width, extent.height) > adapter.getProperties().limits.maxImageDimension2D) {
        throw std::runtime_error{"Device does not support the KTX2 texture parameters"};
    }

    image_ = device.createImageUnique({{}, vk::ImageType::e2D, format, extent, mipLevels, 1,
                                       vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal, usage});
    const auto requirements = device.getImageMemoryRequirements(*image_);
    if (budget) budget->reserve(requirements.size);
    memory_ = detail::allocateMemory(adapter, device, requirements, vk::MemoryPropertyFlagBits::eDeviceLocal);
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
                                     bytes.data(), bytes.size()};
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
