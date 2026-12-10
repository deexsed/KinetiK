#pragma once

#include <vulkan/vulkan.hpp>

#include <filesystem>

namespace kinetik::rendering {

class ColorTexture;

[[nodiscard]] vk::UniqueDeviceMemory allocateImageMemory(
    vk::PhysicalDevice adapter, vk::Device device, vk::Image image);

[[nodiscard]] std::filesystem::path defaultTriangleResourceDirectory();

// Destruction order follows framebuffer -> view -> image -> memory.
struct TriangleFramebuffer {
    TriangleFramebuffer() = default;
    TriangleFramebuffer(TriangleFramebuffer&&) noexcept = default;
    TriangleFramebuffer& operator=(TriangleFramebuffer&& other) noexcept;

private:
    friend class TriangleRenderer;

    struct Attachment {
        vk::UniqueDeviceMemory memory;
        vk::UniqueImage image;
        vk::UniqueImageView view;
    };

    Attachment color_;
    Attachment depth_;

public:
    vk::UniqueFramebuffer handle;
};

// All methods are render-thread only. The caller owns the device, targets and
// submission and texture, and keeps them and the renderer alive until GPU completion.
// The renderer reads the mesh and both shaders from resourceDirectory during construction.
class TriangleRenderer final {
public:
    TriangleRenderer(vk::PhysicalDevice adapter, vk::Device device,
                     vk::Format colorFormat, vk::ImageLayout finalLayout,
                     const std::filesystem::path& resourceDirectory, const ColorTexture& albedo);
    TriangleRenderer(const TriangleRenderer&) = delete;
    TriangleRenderer& operator=(const TriangleRenderer&) = delete;

    [[nodiscard]] TriangleFramebuffer framebuffer(vk::ImageView view, vk::Extent2D extent) const;
    void record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const;

private:
    static constexpr auto samples_ = vk::SampleCountFlagBits::e4;
    vk::PhysicalDevice adapter_;
    vk::Device device_;
    vk::Format colorFormat_;
    vk::UniqueDeviceMemory vertexMemory_;
    vk::UniqueBuffer vertexBuffer_;
    vk::UniqueRenderPass renderPass_;
    vk::UniqueDescriptorSetLayout materialLayout_;
    vk::UniqueDescriptorPool materialPool_;
    vk::DescriptorSet material_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
};

} // namespace kinetik::rendering
