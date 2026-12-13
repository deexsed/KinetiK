#pragma once

#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/pipeline_cache.hpp>

#include <filesystem>
#include <memory>
#include <span>

namespace kinetik::rendering {
namespace detail { class ColorPass; }

inline constexpr std::size_t maxOverlayVertices = 12'288;

// Native-resolution sRGB overlay for a single swapchain. Borrows the device.
// Record and submit in order on the graphics queue. Framebuffers and this pass
// must remain alive until all their submissions complete.
class OverlayPass final {
public:
    // A blit leaves the image in transfer-destination layout. Otherwise the
    // scene must finish with FrameOutput::overlay. Both paths end in present layout.
    OverlayPass(vk::PhysicalDevice adapter, PipelineCache& cache, vk::Format format, bool afterBlit,
                const std::filesystem::path& resources);
    ~OverlayPass();

    [[nodiscard]] vk::UniqueFramebuffer framebuffer(vk::ImageView view, vk::Extent2D extent) const;

    // Positions in output pixels from the upper left. Straight linear RGBA.
    // The command copies the span. Partial triangles and over-budget spans throw
    // std::invalid_argument. Vertices persist across frames until the next upload.
    void upload(vk::CommandBuffer commands, std::span<const DebugVertex> triangles);
    void record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const;

private:
    vk::Device device_;
    vk::UniqueRenderPass pass_;
    std::unique_ptr<detail::ColorPass> colors_;
    std::uint32_t count_{};
};

} // namespace kinetik::rendering
