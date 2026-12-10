#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/color_texture.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/serialization/triangle_mesh.hpp>

#include "host_buffer.hpp"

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

struct Vertex {
    std::array<float, 3> position;
    std::array<float, 2> uv;
};
static_assert(offsetof(Vertex, uv) == 12 && sizeof(Vertex) == 20);

struct TrianglePushConstants {
    std::array<float, 16> projection;
    Float4 translation;
    Float4 tint;
};
static_assert(offsetof(TrianglePushConstants, translation) == 64);
static_assert(offsetof(TrianglePushConstants, tint) == 80);
static_assert(sizeof(TrianglePushConstants) == 96);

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

std::array<Vertex, 3> loadVertices(const std::filesystem::path& resourceDirectory)
{
    std::ifstream file{resourceDirectory / "triangle.kmesh", std::ios::binary};
    if (!file) {
        throw std::runtime_error{"Cannot open triangle.kmesh in the resource directory"};
    }
    const auto mesh = serialization::readTriangleMesh(file);
    std::array<Vertex, 3> vertices{};
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        vertices[i] = {mesh.positions[i], mesh.texcoords[i]};
    }
    return vertices;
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
    return detail::allocateMemory(adapter, device, device.getImageMemoryRequirements(image),
                                  vk::MemoryPropertyFlagBits::eDeviceLocal);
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
                                   const std::filesystem::path& resourceDirectory, const ColorTexture& albedo)
    : adapter_{adapter}, device_{device}, colorFormat_{colorFormat}
{
    requireMultisampling(adapter, colorFormat, colorUsage, samples_, "color");
    requireMultisampling(adapter, depthFormat, depthUsage, samples_, "depth");
    const auto vertices = loadVertices(resourceDirectory);
    detail::HostBuffer geometry{adapter, device, vk::BufferUsageFlagBits::eVertexBuffer,
                                vertices.data(), sizeof(vertices)};
    vertexMemory_ = std::move(geometry.memory);
    vertexBuffer_ = std::move(geometry.buffer);
    renderPass_ = createRenderPass(device, colorFormat, samples_, finalLayout);

    constexpr auto imageType = vk::DescriptorType::eSampledImage;
    constexpr auto samplerType = vk::DescriptorType::eSampler;
    constexpr auto fragmentStage = vk::ShaderStageFlagBits::eFragment;
    const std::array materialBindings{vk::DescriptorSetLayoutBinding{0, imageType, 1, fragmentStage},
                                      vk::DescriptorSetLayoutBinding{1, samplerType, 1, fragmentStage}};
    materialLayout_ = device.createDescriptorSetLayoutUnique({{}, materialBindings});
    const std::array materialSizes{vk::DescriptorPoolSize{imageType, 1}, vk::DescriptorPoolSize{samplerType, 1}};
    materialPool_ = device.createDescriptorPoolUnique({{}, 1, materialSizes});
    material_ = device.allocateDescriptorSets({*materialPool_, *materialLayout_}).front();
    const vk::DescriptorImageInfo image{{}, albedo.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::DescriptorImageInfo sampler{albedo.sampler()};
    const std::array writes{vk::WriteDescriptorSet{material_, 0, 0, 1, imageType, &image},
                            vk::WriteDescriptorSet{material_, 1, 0, 1, samplerType, &sampler}};
    device.updateDescriptorSets(writes, {});

    const vk::PushConstantRange constants{vk::ShaderStageFlagBits::eVertex, 0, sizeof(TrianglePushConstants)};
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, *materialLayout_, constants});
    const auto vertex = loadShader(device, resourceDirectory, "triangle-albedo.vs.spv");
    const auto fragment = loadShader(device, resourceDirectory, "triangle-albedo.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, "PSMain"}};
    const vk::VertexInputBindingDescription binding{0, sizeof(Vertex), vk::VertexInputRate::eVertex};
    const std::array attributes{
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, position)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)}};
    const vk::PipelineVertexInputStateCreateInfo vertexInput{{}, binding, attributes};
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
    commands.bindVertexBuffers(0, *vertexBuffer_, vk::DeviceSize{0});
    commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout_, 0, material_, {});
    const auto draw = [&](float cameraX, float cameraZ, const Float4& tint) {
        const TrianglePushConstants constants{projection, {cameraX, 0.0f, cameraZ, 0.0f}, tint};
        commands.pushConstants(*pipelineLayout_, vk::ShaderStageFlagBits::eVertex, 0,
                               static_cast<std::uint32_t>(sizeof(constants)), &constants);
        commands.draw(3, 1, 0, 0);
    };
    // Draw the near triangle first so its overlap with the far triangle exercises depth testing.
    draw(-0.22f, -1.65f, {1.0f, 1.0f, 1.0f, 1.0f});
    draw(0.24f, -2.40f, {0.35f, 0.35f, 0.35f, 1.0f});
    commands.endRenderPass();
}

} // namespace kinetik::rendering
