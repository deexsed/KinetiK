#pragma once

#include <kinetik/rendering/debug_draw.hpp>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>

namespace kinetik::rendering::detail {

// Record and submit upload/draw pairs in order on one graphics queue. The caller
// keeps this pass, its render pass, and the device alive until pending work completes.
class DebugLinePass final {
public:
    DebugLinePass(vk::PhysicalDevice adapter, vk::Device device, vk::RenderPass renderPass,
                  vk::SampleCountFlagBits samples, const std::filesystem::path& resourceDirectory);
    DebugLinePass(const DebugLinePass&) = delete;
    DebugLinePass& operator=(const DebugLinePass&) = delete;

    // Copies vertices into commands outside a render pass. Throws std::invalid_argument
    // if the span exceeds maxDebugVertices or contains an incomplete pair.
    void recordUpload(vk::CommandBuffer commands, std::span<const DebugVertex> vertices) const;

    // Inside subpass zero, draws the vertex count from the matching upload.
    // The caller sets the viewport and scissor and supplies a column-major projection.
    void draw(vk::CommandBuffer commands, const std::array<float, 16>& projection, std::uint32_t vertexCount) const;

private:
    vk::UniqueDeviceMemory vertexMemory_;
    vk::UniqueBuffer vertexBuffer_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
};

} // namespace kinetik::rendering::detail
