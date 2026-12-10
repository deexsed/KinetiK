#pragma once

#include <vulkan/vulkan.hpp>

#include <array>
#include <filesystem>

namespace kinetik::rendering {

[[nodiscard]] vk::UniqueDeviceMemory allocateImageMemory(
    vk::PhysicalDevice adapter, vk::Device device, vk::Image image);

[[nodiscard]] std::filesystem::path defaultTriangleResourceDirectory();

// Destruction order follows framebuffer -> view -> image -> memory.
struct TriangleFramebuffer {
    vk::UniqueDeviceMemory memory;
    vk::UniqueImage multisampleImage;
    vk::UniqueImageView multisampleView;
    vk::UniqueFramebuffer handle;
};

// All methods are render-thread only. The caller owns the device, targets and
// submission, and keeps them and the renderer alive until GPU completion.
// The renderer reads the mesh and both shaders from resourceDirectory during construction.
class TriangleRenderer final {
public:
    TriangleRenderer(vk::PhysicalDevice adapter, vk::Device device,
                     vk::Format colorFormat, vk::ImageLayout finalLayout,
                     const std::filesystem::path& resourceDirectory);

    [[nodiscard]] TriangleFramebuffer framebuffer(vk::ImageView view, vk::Extent2D extent) const;
    void record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const;

private:
    static constexpr auto samples_ = vk::SampleCountFlagBits::e4;
    vk::PhysicalDevice adapter_;
    vk::Device device_;
    vk::Format colorFormat_;
    vk::UniqueRenderPass renderPass_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
    std::array<std::array<float, 4>, 3> positions_;
};

} // namespace kinetik::rendering
