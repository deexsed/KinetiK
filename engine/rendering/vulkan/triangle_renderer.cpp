#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/triangle_mesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace kinetik::rendering {
namespace {

using Positions = std::array<std::array<float, 4>, 3>;

Positions loadPositions()
{
    const auto path = std::filesystem::path{KINETIK_TRIANGLE_RESOURCES} / "triangle.kmesh";
    std::ifstream file{path, std::ios::binary};
    TriangleMesh mesh;
    if (!file.read(reinterpret_cast<char*>(&mesh), sizeof(mesh)) ||
        file.peek() != std::char_traits<char>::eof() ||
        mesh.magic != TriangleMesh::expectedMagic || mesh.version != TriangleMesh::expectedVersion) {
        throw std::runtime_error{"Invalid compiled triangle: " + path.string()};
    }
    Positions positions{};
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        if (!std::ranges::all_of(mesh.positions[i], [](float value) { return std::isfinite(value); })) {
            throw std::runtime_error{"Non-finite triangle position: " + path.string()};
        }
        std::ranges::copy(mesh.positions[i], positions[i].begin());
        positions[i][3] = 1.0f;
    }
    return positions;
}

vk::UniqueShaderModule loadShader(vk::Device device, const char* fileName)
{
    const auto path = std::filesystem::path{KINETIK_TRIANGLE_RESOURCES} / fileName;
    std::ifstream file{path, std::ios::binary | std::ios::ate};
    const std::streamoff size = file.tellg();
    constexpr std::streamoff wordSize = sizeof(std::uint32_t);
    if (size < 5 * wordSize || size % wordSize != 0 || size > 1024 * 1024) {
        throw std::runtime_error{"Invalid SPIR-V file size: " + path.string()};
    }
    std::vector<std::uint32_t> words(static_cast<std::size_t>(size / wordSize));
    if (!file.seekg(0) || !file.read(reinterpret_cast<char*>(words.data()), size) ||
        words.front() != 0x07230203u) {
        throw std::runtime_error{"Invalid SPIR-V file: " + path.string()};
    }
    return device.createShaderModuleUnique({{}, words});
}

vk::UniqueRenderPass createRenderPass(vk::Device device, vk::Format format,
                                      vk::SampleCountFlagBits samples, vk::ImageLayout finalLayout)
{
    const std::array attachments{
        vk::AttachmentDescription{{}, format, samples, vk::AttachmentLoadOp::eClear,
                                  vk::AttachmentStoreOp::eDontCare, vk::AttachmentLoadOp::eDontCare,
                                  vk::AttachmentStoreOp::eDontCare, vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eColorAttachmentOptimal},
        vk::AttachmentDescription{{}, format, vk::SampleCountFlagBits::e1, vk::AttachmentLoadOp::eDontCare,
                                  vk::AttachmentStoreOp::eStore, vk::AttachmentLoadOp::eDontCare,
                                  vk::AttachmentStoreOp::eDontCare, vk::ImageLayout::eUndefined, finalLayout}};
    const vk::AttachmentReference colorReference{0, vk::ImageLayout::eColorAttachmentOptimal};
    const vk::AttachmentReference resolveReference{1, vk::ImageLayout::eColorAttachmentOptimal};
    const vk::SubpassDescription subpass{{}, vk::PipelineBindPoint::eGraphics, {}, colorReference,
                                         resolveReference};

    const vk::PipelineStageFlags colorStage = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    const vk::AccessFlags colorWrite = vk::AccessFlagBits::eColorAttachmentWrite;
    const vk::SubpassDependency before{VK_SUBPASS_EXTERNAL, 0, colorStage, colorStage, {}, colorWrite};
    if (finalLayout == vk::ImageLayout::ePresentSrcKHR) {
        return device.createRenderPassUnique({{}, attachments, subpass, before});
    }

    const auto fragmentStage = vk::PipelineStageFlagBits::eFragmentShader;
    const std::array dependencies{
        vk::SubpassDependency{VK_SUBPASS_EXTERNAL, 0, fragmentStage | colorStage, colorStage,
                              vk::AccessFlagBits::eShaderRead | colorWrite, colorWrite},
        vk::SubpassDependency{0, VK_SUBPASS_EXTERNAL, colorStage, fragmentStage, colorWrite,
                              vk::AccessFlagBits::eShaderRead}};
    return device.createRenderPassUnique({{}, attachments, subpass, dependencies});
}

} // namespace

vk::UniqueDeviceMemory allocateImageMemory(vk::PhysicalDevice adapter, vk::Device device, vk::Image image)
{
    const auto requirements = device.getImageMemoryRequirements(image);
    const auto properties = adapter.getMemoryProperties();
    for (std::uint32_t index = 0; index < properties.memoryTypeCount; ++index) {
        if ((requirements.memoryTypeBits & (1u << index)) &&
            (properties.memoryTypes[index].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)) {
            return device.allocateMemoryUnique({requirements.size, index});
        }
    }
    throw std::runtime_error{"No device-local memory for the color target"};
}

TriangleRenderer::TriangleRenderer(vk::PhysicalDevice adapter, vk::Device device,
                                   vk::Format colorFormat, vk::ImageLayout finalLayout)
    : adapter_{adapter}, device_{device}, colorFormat_{colorFormat},
      positions_{loadPositions()}
{
    const auto properties = adapter.getImageFormatProperties(colorFormat, vk::ImageType::e2D,
        vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment);
    if (!(properties.sampleCounts & samples_)) {
        throw std::runtime_error{"Color target format does not support 4x MSAA"};
    }
    renderPass_ = createRenderPass(device, colorFormat, samples_, finalLayout);
    const vk::PushConstantRange positions{vk::ShaderStageFlagBits::eVertex, 0, sizeof(Positions)};
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, {}, positions});
    const auto vertex = loadShader(device, "triangle.vs.spv");
    const auto fragment = loadShader(device, "triangle.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, "PSMain"}};
    const vk::PipelineVertexInputStateCreateInfo vertexInput{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{}, vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{{}, 1, nullptr, 1, nullptr};
    const vk::PipelineRasterizationStateCreateInfo rasterization{
        {}, false, false, vk::PolygonMode::eFill, vk::CullModeFlagBits::eNone,
        vk::FrontFace::eCounterClockwise, false, 0.0f, 0.0f, 0.0f, 1.0f};
    const vk::PipelineMultisampleStateCreateInfo samples{{}, samples_};
    vk::PipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                     vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, blendAttachment};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};

    pipeline_ = device.createGraphicsPipelineUnique(
        {}, {{}, stages, &vertexInput, &assembly, nullptr, &viewport, &rasterization,
             &samples, nullptr, &blend, &dynamic, *pipelineLayout_, *renderPass_}).value;
}

TriangleFramebuffer TriangleRenderer::framebuffer(vk::ImageView view, vk::Extent2D extent) const
{
    TriangleFramebuffer target;
    target.multisampleImage = device_.createImageUnique(
        {{}, vk::ImageType::e2D, colorFormat_, {extent.width, extent.height, 1}, 1, 1, samples_,
         vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment});
    target.memory = allocateImageMemory(adapter_, device_, *target.multisampleImage);
    device_.bindImageMemory(*target.multisampleImage, *target.memory, 0);
    target.multisampleView = device_.createImageViewUnique(
        {{}, *target.multisampleImage, vk::ImageViewType::e2D, colorFormat_, {},
         {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
    const std::array attachments{*target.multisampleView, view};
    target.handle = device_.createFramebufferUnique({{}, *renderPass_, attachments, extent.width, extent.height, 1});
    return target;
}

void TriangleRenderer::record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const
{
    const vk::Rect2D area{{0, 0}, extent};
    const vk::ClearValue clear{vk::ClearColorValue{std::array{0.019f, 0.025f, 0.04f, 1.0f}}};
    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                static_cast<float>(extent.height), 0.0f, 1.0f};
    commands.beginRenderPass({*renderPass_, target, area, clear}, vk::SubpassContents::eInline);
    commands.setViewport(0, viewport);
    commands.setScissor(0, area);
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    commands.pushConstants(*pipelineLayout_, vk::ShaderStageFlagBits::eVertex, 0,
                           static_cast<std::uint32_t>(sizeof(positions_)), positions_.data());
    commands.draw(3, 1, 0, 0);
    commands.endRenderPass();
}

} // namespace kinetik::rendering
