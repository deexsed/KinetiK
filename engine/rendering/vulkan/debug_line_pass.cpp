#include "debug_line_pass.hpp"

#include "host_buffer.hpp"
#include "shader_module.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace kinetik::rendering::detail {
namespace {

constexpr auto bufferSize = maxDebugVertices * sizeof(DebugVertex);
static_assert(sizeof(DebugVertex) % 4 == 0);

} // namespace

DebugLinePass::DebugLinePass(vk::PhysicalDevice adapter, vk::Device device, vk::RenderPass renderPass,
                             vk::SampleCountFlagBits samples, const std::filesystem::path& resourceDirectory)
{
    vertexBuffer_ = device.createBufferUnique({{}, bufferSize, vk::BufferUsageFlagBits::eTransferDst |
                                                                vk::BufferUsageFlagBits::eVertexBuffer});
    vertexMemory_ = allocateMemory(adapter, device, device.getBufferMemoryRequirements(*vertexBuffer_),
                                   vk::MemoryPropertyFlagBits::eDeviceLocal);
    device.bindBufferMemory(*vertexBuffer_, *vertexMemory_, 0);

    const vk::PushConstantRange constants{vk::ShaderStageFlagBits::eVertex, 0, sizeof(std::array<float, 16>)};
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, {}, constants});
    const auto vertex = loadShader(device, resourceDirectory, "debug-line.vs.spv");
    const auto fragment = loadShader(device, resourceDirectory, "debug-line.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, "PSMain"}};

    const vk::VertexInputBindingDescription binding{0, sizeof(DebugVertex), vk::VertexInputRate::eVertex};
    const std::array attributes{
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(DebugVertex, position)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(DebugVertex, colorLinear)}};
    const vk::PipelineVertexInputStateCreateInfo vertexInput{{}, binding, attributes};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{}, vk::PrimitiveTopology::eLineList};
    const vk::PipelineViewportStateCreateInfo viewport{{}, 1, nullptr, 1, nullptr};
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.lineWidth = 1.0f;
    const vk::PipelineMultisampleStateCreateInfo multisample{{}, samples};
    const vk::PipelineDepthStencilStateCreateInfo depth{{}, true, false, vk::CompareOp::eLessOrEqual};
    const vk::PipelineColorBlendAttachmentState blendAttachment{
        true, vk::BlendFactor::eSrcAlpha, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
        vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
            vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, blendAttachment};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};
    pipeline_ = device.createGraphicsPipelineUnique(
        {}, {{}, stages, &vertexInput, &assembly, nullptr, &viewport, &rasterization,
             &multisample, &depth, &blend, &dynamic, *pipelineLayout_, renderPass}).value;
}

void DebugLinePass::recordUpload(vk::CommandBuffer commands, std::span<const DebugVertex> vertices) const
{
    if (vertices.size() > maxDebugVertices || vertices.size() % 2 != 0) {
        throw std::invalid_argument{"Invalid debug line vertex count"};
    }
    if (vertices.empty()) {
        return;
    }

    constexpr auto vertexStage = vk::PipelineStageFlagBits::eVertexInput;
    constexpr auto transferStage = vk::PipelineStageFlagBits::eTransfer;
    constexpr auto vertexRead = vk::AccessFlagBits::eVertexAttributeRead;
    constexpr auto transferWrite = vk::AccessFlagBits::eTransferWrite;
    const auto bytes = vertices.size_bytes();
    const vk::BufferMemoryBarrier beforeCopy{vertexRead | transferWrite, transferWrite,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *vertexBuffer_, 0, bytes};
    commands.pipelineBarrier(vertexStage | transferStage, transferStage, {}, {}, beforeCopy, {});
    // vkCmdUpdateBuffer accepts at most 64 KiB per call, in whole 32-bit words.
    constexpr std::size_t chunkBytes = 65'536;
    const auto data = std::as_bytes(vertices);
    for (std::size_t offset = 0; offset < bytes; offset += chunkBytes) {
        commands.updateBuffer(*vertexBuffer_, offset, std::min(bytes - offset, chunkBytes), data.data() + offset);
    }
    const vk::BufferMemoryBarrier afterCopy{transferWrite, vertexRead,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *vertexBuffer_, 0, bytes};
    commands.pipelineBarrier(transferStage, vertexStage, {}, {}, afterCopy, {});
}

void DebugLinePass::draw(vk::CommandBuffer commands, const std::array<float, 16>& projection,
                         std::uint32_t vertexCount) const
{
    if (vertexCount == 0) {
        return;
    }
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    commands.bindVertexBuffers(0, *vertexBuffer_, vk::DeviceSize{0});
    commands.pushConstants(*pipelineLayout_, vk::ShaderStageFlagBits::eVertex, 0,
                           static_cast<std::uint32_t>(sizeof(projection)), projection.data());
    commands.draw(vertexCount, 1, 0, 0);
}

} // namespace kinetik::rendering::detail
