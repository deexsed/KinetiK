#include "thumbnail_renderer.hpp"

#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/rendering/editor_camera.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>

#include <QColorSpace>
#include <QScopeGuard>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace {

using kinetik::rendering::EditorCamera;
using kinetik::rendering::SolidMeshInstance;
using kinetik::rendering::SolidMeshSource;
using kinetik::rendering::TriangleFramebuffer;
using kinetik::rendering::TriangleRenderer;

constexpr auto format = vk::Format::eR8G8B8A8Srgb;
constexpr auto renderLayout = vk::ImageLayout::eColorAttachmentOptimal;
constexpr vk::Extent2D extent{ThumbnailRenderer::edge, ThumbnailRenderer::edge};
constexpr vk::DeviceSize pixelBytes = extent.width * extent.height * 4;
constexpr vk::ImageSubresourceRange colorRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

std::array<double, 16> normalizedModel(const kinetik::serialization::Mesh& mesh)
{
    if (mesh.vertices.empty()) {
        throw std::invalid_argument{"Thumbnail mesh has no vertices"};
    }
    auto low = mesh.vertices.front().position;
    auto high = low;
    for (const auto& vertex : mesh.vertices) {
        for (std::size_t axis = 0; axis < low.size(); ++axis) {
            const auto value = vertex.position[axis];
            if (!std::isfinite(value)) {
                throw std::invalid_argument{"Thumbnail mesh bounds are not finite"};
            }
            low[axis] = std::min(low[axis], value);
            high[axis] = std::max(high[axis], value);
        }
    }
    std::array<double, 3> centre{};
    std::array<double, 3> halfExtent{};
    for (std::size_t axis = 0; axis < centre.size(); ++axis) {
        const auto minimum = static_cast<double>(low[axis]);
        const auto maximum = static_cast<double>(high[axis]);
        centre[axis] = std::midpoint(minimum, maximum);
        halfExtent[axis] = (maximum - minimum) * 0.5;
    }
    const auto radius = std::hypot(halfExtent[0], halfExtent[1], halfExtent[2]);
    if (radius == 0.0) {
        throw std::invalid_argument{"Thumbnail mesh bounds have no extent"};
    }
    const auto scale = 1.0 / radius;
    return {scale, 0.0, 0.0, 0.0, 0.0, scale, 0.0, 0.0, 0.0, 0.0, scale, 0.0,
            -centre[0] * scale, -centre[1] * scale, -centre[2] * scale, 1.0};
}

std::uint32_t readbackMemoryType(vk::PhysicalDevice adapter, const vk::MemoryRequirements& requirements)
{
    const auto properties = adapter.getMemoryProperties();
    std::optional<std::uint32_t> visible;
    for (std::uint32_t index = 0; index < properties.memoryTypeCount; ++index) {
        const auto flags = properties.memoryTypes[index].propertyFlags;
        if ((requirements.memoryTypeBits & (1u << index)) && (flags & vk::MemoryPropertyFlagBits::eHostVisible)) {
            if (flags & vk::MemoryPropertyFlagBits::eHostCoherent) {
                return index;
            }
            if (!visible) {
                visible = index;
            }
        }
    }
    if (!visible) {
        throw std::runtime_error{"Thumbnail readback requires host-visible memory"};
    }
    return *visible;
}

} // namespace

struct ThumbnailRenderer::Impl {
    Impl(vk::PhysicalDevice adapter, kinetik::rendering::PipelineCache& cache, vk::Queue graphicsQueue,
         std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory)
        : device{cache.device()}, queue{graphicsQueue},
          renderer{adapter, cache, queue, queueFamily, format, renderLayout, resourceDirectory}
    {
        constexpr auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
        image = device.createImageUnique({{}, vk::ImageType::e2D, format, {extent.width, extent.height, 1}, 1, 1,
                                          vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal, usage});
        imageMemory = kinetik::rendering::allocateImageMemory(adapter, device, *image);
        device.bindImageMemory(*image, *imageMemory, 0);
        view = device.createImageViewUnique({{}, *image, vk::ImageViewType::e2D, format, {}, colorRange});
        target = renderer.framebuffer(*view, extent);

        pixels = device.createBufferUnique({{}, pixelBytes, vk::BufferUsageFlagBits::eTransferDst});
        const auto requirements = device.getBufferMemoryRequirements(*pixels);
        const auto memoryType = readbackMemoryType(adapter, requirements);
        pixelMemory = device.allocateMemoryUnique({requirements.size, memoryType});
        device.bindBufferMemory(*pixels, *pixelMemory, 0);
        coherent = static_cast<bool>(adapter.getMemoryProperties().memoryTypes[memoryType].propertyFlags &
                                     vk::MemoryPropertyFlagBits::eHostCoherent);

        pool = device.createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eTransient, queueFamily});
        auto buffers = device.allocateCommandBuffersUnique({*pool, vk::CommandBufferLevel::ePrimary, 1});
        commands = std::move(buffers.front());
        completion = device.createFenceUnique({});
    }

    ~Impl()
    {
        if (inFlight) {
            const VkFence fence = *completion;
            // Complete only our own submission before Qt destroys the shared device.
            static_cast<void>(vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max()));
        }
    }

    void submit(const std::shared_ptr<const kinetik::forge::CompiledGltfModel>& model,
                std::optional<kinetik::world::SurfaceFinish> finish)
    {
        const std::array instances{SolidMeshInstance{0, normalizedModel(model->mesh), finish}};
        if (uploaded.lock() != model) {
            const std::array meshes{SolidMeshSource{&model->mesh, model->materials, model->textures}};
            renderer.setSolidScene(meshes);
            uploaded = model;
        }
        EditorCamera camera;
        static_cast<void>(camera.orbit(100.0, 45.0));
        static_cast<void>(camera.frameSphere({0.0f, 0.0f, 0.0f}, 1.0, 1.0));

        device.resetCommandPool(*pool);
        commands->begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        // On reuse, finish the previous copy's image read before discarding it.
        const vk::MemoryBarrier reuseImage{vk::AccessFlagBits::eTransferRead, vk::AccessFlagBits::eColorAttachmentWrite};
        commands->pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eColorAttachmentOutput,
                                  {}, reuseImage, {}, {});
        renderer.record(*commands, target, extent, camera.viewProjection(1.0f), {}, instances);
        const vk::ImageMemoryBarrier copyImage{vk::AccessFlagBits::eColorAttachmentWrite, vk::AccessFlagBits::eTransferRead,
            renderLayout, vk::ImageLayout::eTransferSrcOptimal, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
            *image, colorRange};
        commands->pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput, vk::PipelineStageFlagBits::eTransfer,
                                  {}, {}, {}, copyImage);
        const vk::BufferImageCopy copy{0, 0, 0, {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, {},
                                       {extent.width, extent.height, 1}};
        commands->copyImageToBuffer(*image, vk::ImageLayout::eTransferSrcOptimal, *pixels, copy);
        const vk::BufferMemoryBarrier readPixels{vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eHostRead,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *pixels, 0, pixelBytes};
        commands->pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost,
                                  {}, {}, readPixels, {});
        commands->end();

        vk::SubmitInfo submitInfo{};
        submitInfo.setCommandBuffers(*commands);
        device.resetFences(*completion);
        queue.submit(submitInfo, *completion);
        inFlight = true;
    }

    QImage readImage() const
    {
        // The fixed Vulkan format stores R, G, B, A bytes with sRGB RGB components.
        QImage result{ThumbnailRenderer::edge, ThumbnailRenderer::edge, QImage::Format_RGBA8888};
        if (result.isNull()) {
            return {};
        }
        const auto* data = device.mapMemory(*pixelMemory, 0, VK_WHOLE_SIZE);
        const auto unmap = qScopeGuard([&] { device.unmapMemory(*pixelMemory); });
        if (!coherent) {
            device.invalidateMappedMemoryRanges(vk::MappedMemoryRange{*pixelMemory, 0, VK_WHOLE_SIZE});
        }
        std::memcpy(result.bits(), data, pixelBytes);
        result.setColorSpace(QColorSpace::SRgb);
        return result;
    }

    vk::Device device;
    vk::Queue queue;
    TriangleRenderer renderer;
    std::weak_ptr<const kinetik::forge::CompiledGltfModel> uploaded;
    vk::UniqueDeviceMemory imageMemory;
    vk::UniqueImage image;
    vk::UniqueImageView view;
    TriangleFramebuffer target;
    vk::UniqueDeviceMemory pixelMemory;
    vk::UniqueBuffer pixels;
    vk::UniqueCommandPool pool;
    vk::UniqueCommandBuffer commands;
    vk::UniqueFence completion;
    bool coherent = false;
    bool inFlight = false;
};

ThumbnailRenderer::ThumbnailRenderer(vk::PhysicalDevice adapter, kinetik::rendering::PipelineCache& cache, vk::Queue queue,
                                     std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory)
    : impl_{std::make_unique<Impl>(adapter, cache, queue, queueFamily, resourceDirectory)}
{}

ThumbnailRenderer::~ThumbnailRenderer() = default;

bool ThumbnailRenderer::start(const std::shared_ptr<const kinetik::forge::CompiledGltfModel>& model,
                              std::optional<kinetik::world::SurfaceFinish> finish) noexcept
{
    if (busy() || !model) {
        return false;
    }
    try {
        impl_->submit(model, finish);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool ThumbnailRenderer::busy() const noexcept
{
    return impl_->inFlight;
}

std::optional<QImage> ThumbnailRenderer::poll() noexcept
{
    if (!busy()) {
        return std::nullopt;
    }
    try {
        if (impl_->device.getFenceStatus(*impl_->completion) == vk::Result::eNotReady) {
            return std::nullopt;
        }
        impl_->inFlight = false;
        return impl_->readImage();
    } catch (const std::exception&) {
        impl_->inFlight = false;
        return QImage{};
    }
}
