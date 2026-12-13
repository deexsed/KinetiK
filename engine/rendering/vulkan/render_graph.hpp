#pragma once

#include <kinetik/rendering/triangle_renderer.hpp>

#include <vector>

namespace kinetik::rendering::detail {

inline constexpr auto depthFormat = vk::Format::eD32Sfloat;
inline constexpr auto hdrFormat = vk::Format::eR16G16B16A16Sfloat;

// A compiled graphics pass group owns all references. Only create() builds
// Vulkan structs with borrowed pointers, so moving a graph cannot invalidate them.
struct RenderGraph {
    struct Pass {
        vk::AttachmentReference color{VK_ATTACHMENT_UNUSED};
        vk::AttachmentReference resolve{VK_ATTACHMENT_UNUSED};
        vk::AttachmentReference depth{VK_ATTACHMENT_UNUSED};
        vk::AttachmentReference input{VK_ATTACHMENT_UNUSED};
    };

    std::vector<Pass> passes;
    std::vector<vk::AttachmentDescription> attachments;
    std::vector<vk::SubpassDependency> dependencies;

    [[nodiscard]] vk::UniqueRenderPass create(vk::Device device) const;
};

[[nodiscard]] RenderGraph sceneGraph(vk::Format format, vk::SampleCountFlagBits samples, FrameOutput output);
[[nodiscard]] RenderGraph shadowGraph();

} // namespace kinetik::rendering::detail
