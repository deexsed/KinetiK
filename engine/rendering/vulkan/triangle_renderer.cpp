#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/serialization/triangle_mesh.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kinetik::rendering {
namespace {

using Float4 = std::array<float, 4>;
using Positions = std::array<Float4, 3>;

struct TrianglePushConstants {
    std::array<float, 16> projection;
    Positions positions;
    Float4 tint;
};
static_assert(offsetof(TrianglePushConstants, positions) == 64);
static_assert(offsetof(TrianglePushConstants, tint) == 112);
static_assert(sizeof(TrianglePushConstants) == 128);

constexpr auto depthFormat = vk::Format::eD32Sfloat;
constexpr auto colorUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment;
constexpr auto depthUsage = vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransientAttachment;

void requireMultisampling(vk::PhysicalDevice adapter, vk::Format format, vk::ImageUsageFlags usage,
                          vk::SampleCountFlagBits samples, const char* attachment)
{
    vk::ImageFormatProperties properties{};
    const auto result = adapter.getImageFormatProperties(format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
                                                          usage, {}, &properties);
    if (result != vk::Result::eSuccess) {
        throw std::runtime_error{std::string{"Cannot query Vulkan "} + attachment + " attachment " +
                                 vk::to_string(format) + ": " + vk::to_string(result)};
    }
    if (!(properties.sampleCounts & samples)) {
        throw std::runtime_error{std::string{attachment} + " attachment " + vk::to_string(format) +
                                 " does not support 4x MSAA"};
    }
}

Positions loadPositions(const std::filesystem::path& resourceDirectory)
{
    std::ifstream file{resourceDirectory / "triangle.kmesh", std::ios::binary};
    if (!file) {
        throw std::runtime_error{"Cannot open triangle.kmesh in the resource directory"};
    }
    const auto mesh = serialization::readTriangleMesh(file);
    Positions positions{};
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        std::ranges::copy(mesh.positions[i], positions[i].begin());
        positions[i][3] = 1.0f;
    }
    return positions;
}

vk::UniqueShaderModule loadShader(vk::Device device, const std::filesystem::path& resourceDirectory,
                                  const char* fileName)
{
    std::ifstream file{resourceDirectory / fileName, std::ios::binary | std::ios::ate};
    const std::streamoff size = file.tellg();
    constexpr std::streamoff wordSize = sizeof(std::uint32_t);
    if (size < 5 * wordSize || size % wordSize != 0 || size > 1024 * 1024) {
        throw std::runtime_error{std::string{"Cannot read SPIR-V module or size is invalid: "} + fileName};
    }
    std::vector<std::uint32_t> words(static_cast<std::size_t>(size / wordSize));
    if (!file.seekg(0) || !file.read(reinterpret_cast<char*>(words.data()), size) ||
        words.front() != 0x07230203u) {
        throw std::runtime_error{std::string{"Invalid SPIR-V file: "} + fileName};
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
                                  vk::AttachmentStoreOp::eDontCare, vk::ImageLayout::eUndefined, finalLayout},
        vk::AttachmentDescription{{}, depthFormat, samples, vk::AttachmentLoadOp::eClear,
                                  vk::AttachmentStoreOp::eDontCare, vk::AttachmentLoadOp::eDontCare,
                                  vk::AttachmentStoreOp::eDontCare, vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eDepthStencilAttachmentOptimal}};
    const vk::AttachmentReference colorReference{0, vk::ImageLayout::eColorAttachmentOptimal};
    const vk::AttachmentReference resolveReference{1, vk::ImageLayout::eColorAttachmentOptimal};
    const vk::AttachmentReference depthReference{2, vk::ImageLayout::eDepthStencilAttachmentOptimal};
    const vk::SubpassDescription subpass{{}, vk::PipelineBindPoint::eGraphics, {}, colorReference,
                                         resolveReference, &depthReference};

    constexpr auto colorStage = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    constexpr auto colorWrite = vk::AccessFlagBits::eColorAttachmentWrite;
    constexpr auto attachmentStages = colorStage | vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                      vk::PipelineStageFlagBits::eLateFragmentTests;
    constexpr auto attachmentWrites = colorWrite | vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    constexpr auto attachmentAccess = attachmentWrites | vk::AccessFlagBits::eDepthStencilAttachmentRead;
    vk::SubpassDependency before{VK_SUBPASS_EXTERNAL, 0, attachmentStages, attachmentStages,
                                 attachmentWrites, attachmentAccess};
    if (finalLayout == vk::ImageLayout::ePresentSrcKHR) {
        return device.createRenderPassUnique({{}, attachments, subpass, before});
    }

    constexpr auto fragmentStage = vk::PipelineStageFlagBits::eFragmentShader;
    before.srcStageMask |= fragmentStage;
    before.srcAccessMask |= vk::AccessFlagBits::eShaderRead;
    const std::array dependencies{before,
        vk::SubpassDependency{0, VK_SUBPASS_EXTERNAL, colorStage, fragmentStage, colorWrite,
                              vk::AccessFlagBits::eShaderRead}};
    return device.createRenderPassUnique({{}, attachments, subpass, dependencies});
}

} // namespace

std::filesystem::path defaultTriangleResourceDirectory()
{
    return KINETIK_TRIANGLE_RESOURCES;
}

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
    throw std::runtime_error{"No device-local memory for the Vulkan image"};
}

TriangleFramebuffer& TriangleFramebuffer::operator=(TriangleFramebuffer&& other) noexcept
{
    if (this != &other) {
        // Release the old framebuffer before its attachments, even on replacement.
        const TriangleFramebuffer previous{std::move(*this)};
        color_ = std::move(other.color_);
        depth_ = std::move(other.depth_);
        handle = std::move(other.handle);
    }
    return *this;
}

TriangleRenderer::TriangleRenderer(vk::PhysicalDevice adapter, vk::Device device,
                                   vk::Format colorFormat, vk::ImageLayout finalLayout,
                                   const std::filesystem::path& resourceDirectory)
    : adapter_{adapter}, device_{device}, colorFormat_{colorFormat},
      positions_{loadPositions(resourceDirectory)}
{
    requireMultisampling(adapter, colorFormat, colorUsage, samples_, "color");
    requireMultisampling(adapter, depthFormat, depthUsage, samples_, "depth");
    renderPass_ = createRenderPass(device, colorFormat, samples_, finalLayout);
    const vk::PushConstantRange constants{vk::ShaderStageFlagBits::eVertex, 0, sizeof(TrianglePushConstants)};
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, {}, constants});
    const auto vertex = loadShader(device, resourceDirectory, "triangle-depth.vs.spv");
    const auto fragment = loadShader(device, resourceDirectory, "triangle-depth.ps.spv");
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
    const vk::PipelineDepthStencilStateCreateInfo depth{{}, true, true, vk::CompareOp::eLess};
    vk::PipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                     vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, blendAttachment};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};

    pipeline_ = device.createGraphicsPipelineUnique(
        {}, {{}, stages, &vertexInput, &assembly, nullptr, &viewport, &rasterization,
             &samples, &depth, &blend, &dynamic, *pipelineLayout_, *renderPass_}).value;
}

TriangleFramebuffer TriangleRenderer::framebuffer(vk::ImageView view, vk::Extent2D extent) const
{
    const auto createAttachment = [&](vk::Format format, vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect) {
        TriangleFramebuffer::Attachment attachment;
        attachment.image = device_.createImageUnique(
            {{}, vk::ImageType::e2D, format, {extent.width, extent.height, 1}, 1, 1, samples_,
             vk::ImageTiling::eOptimal, usage});
        attachment.memory = allocateImageMemory(adapter_, device_, *attachment.image);
        device_.bindImageMemory(*attachment.image, *attachment.memory, 0);
        attachment.view = device_.createImageViewUnique(
            {{}, *attachment.image, vk::ImageViewType::e2D, format, {}, {aspect, 0, 1, 0, 1}});
        return attachment;
    };
    TriangleFramebuffer target;
    target.color_ = createAttachment(colorFormat_, colorUsage, vk::ImageAspectFlagBits::eColor);
    target.depth_ = createAttachment(depthFormat, depthUsage, vk::ImageAspectFlagBits::eDepth);
    const std::array attachments{*target.color_.view, view, *target.depth_.view};
    target.handle = device_.createFramebufferUnique({{}, *renderPass_, attachments, extent.width, extent.height, 1});
    return target;
}

void TriangleRenderer::record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent) const
{
    const vk::Rect2D area{{0, 0}, extent};
    const std::array clear{
        vk::ClearValue{vk::ClearColorValue{std::array{0.019f, 0.025f, 0.04f, 1.0f}}},
        vk::ClearValue{}, // The resolve attachment is overwritten by the pass.
        vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}}};
    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                static_cast<float>(extent.height), 0.0f, 1.0f};
    const auto projection = perspectiveProjection(std::numbers::pi_v<float> / 3.0f,
                                                   viewport.width / viewport.height, 0.1f, 100.0f);
    commands.beginRenderPass({*renderPass_, target, area, clear}, vk::SubpassContents::eInline);
    commands.setViewport(0, viewport);
    commands.setScissor(0, area);
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
    const auto draw = [&](float cameraX, float cameraZ, const Float4& tint) {
        TrianglePushConstants constants{projection, positions_, tint};
        for (auto& vertex : constants.positions) {
            vertex[0] += cameraX;
            vertex[2] += cameraZ;
        }
        commands.pushConstants(*pipelineLayout_, vk::ShaderStageFlagBits::eVertex, 0,
                               static_cast<std::uint32_t>(sizeof(constants)), &constants);
        commands.draw(3, 1, 0, 0);
    };
    // Draw the near triangle first so its overlap with the far triangle exercises depth testing.
    draw(-0.22f, -1.65f, {0.12f, 0.76f, 0.94f, 1.0f});
    draw(0.24f, -2.40f, {0.96f, 0.46f, 0.14f, 1.0f});
    commands.endRenderPass();
}

} // namespace kinetik::rendering
