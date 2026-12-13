#pragma once

#include <kinetik/rendering/pipeline_cache.hpp>

#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <filesystem>

namespace kinetik::rendering::detail {

// One square shadow map per renderer. Submit all writes and fragment reads in
// order on the same graphics queue. Keep this pass and its borrowed device
// alive until those submissions complete.
class ShadowPass final {
public:
    static constexpr std::uint32_t instanceStride = 176;
    static constexpr std::uint32_t lightMatrixOffset = 112;

    // Resolution is in texels. Throws for invalid extents, unsupported D32
    // comparison sampling, shader errors or Vulkan resource creation failures.
    ShadowPass(vk::PhysicalDevice adapter, PipelineCache& cache, const std::filesystem::path& resourceDirectory,
               std::uint32_t resolution, vk::DescriptorSetLayout materialLayout);
    ShadowPass(const ShadowPass&) = delete;
    ShadowPass& operator=(const ShadowPass&) = delete;

    // Borrowed set 1 for the receiving fragment shader. Sample only after end().
    [[nodiscard]] vk::DescriptorSetLayout layout() const noexcept { return *layout_; }
    [[nodiscard]] vk::DescriptorSet set() const noexcept { return set_; }

    // Record outside any other render pass. Between begin and end, bind
    // MeshVertex data at binding 0 and per-instance light transforms at 1.
    void begin(vk::CommandBuffer commands) const;
    // A null descriptor selects the depth-only pipeline for opaque casters.
    void bindCaster(vk::CommandBuffer commands, vk::DescriptorSet mask) const;
    void end(vk::CommandBuffer commands) const;

private:
    vk::Extent2D extent_;
    vk::UniqueDeviceMemory memory_;
    vk::UniqueImage image_;
    vk::UniqueImageView view_;
    vk::UniqueSampler sampler_;
    vk::UniqueDescriptorSetLayout layout_;
    vk::UniqueDescriptorPool pool_;
    vk::DescriptorSet set_; // Released with the pool.
    vk::UniqueRenderPass pass_;
    vk::UniqueFramebuffer framebuffer_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
    vk::UniquePipeline maskedPipeline_;
};

} // namespace kinetik::rendering::detail
