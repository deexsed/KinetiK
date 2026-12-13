#include "debug_line_pass.hpp"

#include "shader_module.hpp"
#include <kinetik/rendering/quality.hpp>
#include <kinetik/rendering/overlay_pass.hpp>

#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace kinetik::rendering::detail {
namespace {

static_assert(sizeof(DebugVertex) % 4 == 0);

} // namespace

ColorPass::ColorPass(vk::PhysicalDevice adapter, PipelineCache& cache, vk::RenderPass renderPass,
                     vk::SampleCountFlagBits samples, const std::filesystem::path& resourceDirectory, Mode mode)
    : primitiveSize_{mode == Mode::guides ? 2u : 3u},
      vertices_{adapter, cache.device(), sizeof(DebugVertex) *
          (mode == Mode::guides ? maxDebugVertices : mode == Mode::overlay ? maxOverlayVertices : maxEffectVertices)}
{
    const auto device = cache.device();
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
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{},
        mode == Mode::guides ? vk::PrimitiveTopology::eLineList : vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{{}, 1, nullptr, 1, nullptr};
    vk::PipelineRasterizationStateCreateInfo rasterization{};
    rasterization.lineWidth = 1.0f;
    const vk::PipelineMultisampleStateCreateInfo multisample{{}, samples};
    const vk::PipelineDepthStencilStateCreateInfo depth{{}, mode != Mode::overlay, false, vk::CompareOp::eLessOrEqual};
    const vk::PipelineColorBlendAttachmentState blendAttachment{
        true, vk::BlendFactor::eSrcAlpha, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
        vk::BlendFactor::eOne, vk::BlendFactor::eOneMinusSrcAlpha, vk::BlendOp::eAdd,
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
            vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, blendAttachment};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};
    pipeline_ = cache.create({{}, stages, &vertexInput, &assembly, nullptr, &viewport, &rasterization,
             &multisample, &depth, &blend, &dynamic, *pipelineLayout_, renderPass});
}

void ColorPass::recordUpload(vk::CommandBuffer commands, std::span<const DebugVertex> vertices) const
{
    if (vertices.size() > vertices_.capacity / sizeof(DebugVertex) || vertices.size() % primitiveSize_ != 0) {
        throw std::invalid_argument{"Invalid color pass vertex count"};
    }
    if (vertices.empty()) {
        return;
    }

    vertices_.upload(commands, std::as_bytes(vertices));
}

void ColorPass::draw(vk::CommandBuffer commands, const std::array<float, 16>& projection,
                         std::uint32_t vertexCount) const
{
    if (vertexCount == 0) {
        return;
    }
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    commands.bindVertexBuffers(0, *vertices_.buffer, vk::DeviceSize{0});
    commands.pushConstants(*pipelineLayout_, vk::ShaderStageFlagBits::eVertex, 0,
                           static_cast<std::uint32_t>(sizeof(projection)), projection.data());
    commands.draw(vertexCount, 1, 0, 0);
}

} // namespace kinetik::rendering::detail
