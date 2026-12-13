#include <kinetik/rendering/overlay_pass.hpp>

#include "debug_line_pass.hpp"

namespace kinetik::rendering {

OverlayPass::OverlayPass(vk::PhysicalDevice adapter, PipelineCache& cache, vk::Format format,
                         bool afterBlit, const std::filesystem::path& resources)
    : device_{cache.device()}
{
    using Layout = vk::ImageLayout;
    using Access = vk::AccessFlagBits;
    using Stage = vk::PipelineStageFlagBits;
    constexpr auto samples = vk::SampleCountFlagBits::e1;
    const vk::AttachmentDescription color{{}, format, samples, vk::AttachmentLoadOp::eLoad,
        vk::AttachmentStoreOp::eStore, vk::AttachmentLoadOp::eDontCare, vk::AttachmentStoreOp::eDontCare,
        afterBlit ? Layout::eTransferDstOptimal : Layout::eColorAttachmentOptimal, Layout::ePresentSrcKHR};
    const vk::AttachmentReference attachment{0, Layout::eColorAttachmentOptimal};
    const vk::SubpassDescription subpass{{}, vk::PipelineBindPoint::eGraphics, {}, attachment};
    const vk::SubpassDependency load{VK_SUBPASS_EXTERNAL, 0,
        afterBlit ? Stage::eTransfer : Stage::eColorAttachmentOutput, Stage::eColorAttachmentOutput,
        afterBlit ? Access::eTransferWrite : Access::eColorAttachmentWrite,
        Access::eColorAttachmentRead | Access::eColorAttachmentWrite};
    pass_ = device_.createRenderPassUnique({{}, color, subpass, load});
    colors_ = std::make_unique<detail::ColorPass>(adapter, cache, *pass_, samples, resources,
                                                  detail::ColorPass::Mode::overlay);
}

OverlayPass::~OverlayPass() = default;

vk::UniqueFramebuffer OverlayPass::framebuffer(vk::ImageView view, vk::Extent2D extent) const
{
    return device_.createFramebufferUnique({{}, *pass_, view, extent.width, extent.height, 1});
}

void OverlayPass::upload(vk::CommandBuffer commands, std::span<const DebugVertex> triangles)
{
    colors_->recordUpload(commands, triangles);
    count_ = static_cast<std::uint32_t>(triangles.size());
}

void OverlayPass::record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const
{
    const vk::Rect2D area{{0, 0}, extent};
    const auto width = static_cast<float>(extent.width);
    const auto height = static_cast<float>(extent.height);
    commands.beginRenderPass({*pass_, target, area}, vk::SubpassContents::eInline);
    commands.setViewport(0, vk::Viewport{0, 0, width, height, 0, 1});
    commands.setScissor(0, area);
    colors_->draw(commands, {2 / width, 0, 0, 0, 0, 2 / height, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1}, count_);
    commands.endRenderPass();
}

} // namespace kinetik::rendering
