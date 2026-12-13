#pragma once

#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/overlay_pass.hpp>

#include <array>

namespace kinetik::sandbox {

// Native scale renders straight into the swapchain. At reduced scale each
// acquired image owns a matching sRGB render target until swapchain retirement.
struct PresentationTarget {
    vk::Image destination;
    vk::UniqueDeviceMemory memory;
    vk::UniqueImage scaled;
    vk::UniqueImageView view;
    rendering::TriangleFramebuffer framebuffer;
    vk::UniqueImageView outputView;
    vk::UniqueFramebuffer overlayFramebuffer;
    vk::UniqueSemaphore rendered;

    PresentationTarget(vk::PhysicalDevice adapter, vk::Device device, vk::Image image, vk::Format format,
                       vk::Extent2D renderSize, vk::Extent2D output, const rendering::TriangleRenderer& renderer,
                       const rendering::OverlayPass* overlay)
        : destination{image}
    {
        if (renderSize != output) {
            constexpr auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
            scaled = device.createImageUnique({{}, vk::ImageType::e2D, format, {renderSize.width, renderSize.height, 1},
                1, 1, vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal, usage});
            memory = rendering::allocateImageMemory(adapter, device, *scaled);
            device.bindImageMemory(*scaled, *memory, 0);
        }
        view = device.createImageViewUnique({{}, scaled ? *scaled : image, vk::ImageViewType::e2D, format, {},
                                             {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
        framebuffer = renderer.framebuffer(*view, renderSize);
        if (overlay) {
            if (scaled) {
                outputView = device.createImageViewUnique({{}, image, vk::ImageViewType::e2D, format, {},
                                                           {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
            }
            overlayFramebuffer = overlay->framebuffer(scaled ? *outputView : *view, output);
        }
        rendered = device.createSemaphoreUnique({});
    }

    void resolve(vk::CommandBuffer commands, vk::Extent2D source, vk::Extent2D output) const
    {
        if (!scaled) return;
        constexpr auto transfer = vk::PipelineStageFlagBits::eTransfer;
        constexpr auto write = vk::AccessFlagBits::eTransferWrite;
        constexpr auto dst = vk::ImageLayout::eTransferDstOptimal;
        constexpr auto color = vk::ImageAspectFlagBits::eColor;
        constexpr vk::ImageSubresourceRange range{color, 0, 1, 0, 1};
        constexpr vk::ImageSubresourceLayers layer{color, 0, 0, 1};
        constexpr auto ignored = VK_QUEUE_FAMILY_IGNORED;
        const vk::ImageMemoryBarrier before{{}, write, vk::ImageLayout::eUndefined, dst, ignored, ignored, destination, range};
        commands.pipelineBarrier(transfer, transfer, {}, {}, {}, before);
        const auto corners = [](vk::Extent2D size) {
            return std::array{vk::Offset3D{}, vk::Offset3D{static_cast<int>(size.width), static_cast<int>(size.height), 1}};
        };
        const vk::ImageBlit region{layer, corners(source), layer, corners(output)};
        commands.blitImage(*scaled, vk::ImageLayout::eTransferSrcOptimal, destination, dst, region, vk::Filter::eLinear);
        // The overlay render pass consumes the transfer write and presents its result.
        if (overlayFramebuffer) return;
        const vk::ImageMemoryBarrier after{write, {}, dst, vk::ImageLayout::ePresentSrcKHR, ignored, ignored, destination, range};
        commands.pipelineBarrier(transfer, vk::PipelineStageFlagBits::eBottomOfPipe, {}, {}, {}, after);
    }
};

} // namespace kinetik::sandbox
