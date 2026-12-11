#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/color_texture.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/visual_material.hpp>
#include <kinetik/serialization/mesh.hpp>

#include "debug_line_pass.hpp"
#include "host_buffer.hpp"
#include "shader_module.hpp"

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

using Vertex = serialization::MeshVertex;
static_assert(offsetof(Vertex, position) == 0 && offsetof(Vertex, texcoord) == 12 &&
              offsetof(Vertex, normal) == 20 && sizeof(Vertex) == 32);

struct TrianglePushConstants {
    std::array<float, 16> projection;
    Float4 translation;
    Float4 baseColor;
    Float4 lightDirectionAndAmbient;
};
static_assert(offsetof(TrianglePushConstants, translation) == 64);
static_assert(offsetof(TrianglePushConstants, baseColor) == 80);
static_assert(offsetof(TrianglePushConstants, lightDirectionAndAmbient) == 96);
static_assert(sizeof(TrianglePushConstants) == 112);

constexpr auto depthFormat = vk::Format::eD32Sfloat;
constexpr auto shaderStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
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

serialization::Mesh loadDemoMesh(const std::filesystem::path& resourceDirectory)
{
    std::ifstream file{resourceDirectory / "triangle.kmesh", std::ios::binary};
    if (!file) {
        throw std::runtime_error{"Cannot open triangle.kmesh in the resource directory"};
    }
    return serialization::readMesh(file);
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

struct detail::TriangleGeometry {
    TriangleGeometry(vk::PhysicalDevice adapter, vk::Device device, serialization::Mesh mesh)
        // Host-coherent writes finish before the first submission that uses either buffer.
        : vertices{adapter, device, vk::BufferUsageFlagBits::eVertexBuffer,
                   mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex)},
          indices{adapter, device, vk::BufferUsageFlagBits::eIndexBuffer,
                  mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t)},
          primitives{std::move(mesh.primitives)}
    {
    }

    HostBuffer vertices;
    HostBuffer indices;
    std::vector<serialization::MeshPrimitive> primitives;
};

std::filesystem::path defaultTriangleResourceDirectory()
{
    return KINETIK_TRIANGLE_RESOURCES;
}

std::span<const DebugVertex> triangleSceneDebugVertices()
{
    static const DebugDraw guides = [] {
        DebugDraw batch;
        const auto addLine = [&](std::array<float, 3> start, std::array<float, 3> end, const Float4& color) {
            if (!batch.line(start, end, color)) {
                throw std::logic_error{"Invalid triangle scene guide"};
            }
        };
        constexpr Float4 grid{0.073f, 0.105f, 0.15f, 1.0f};
        for (int rear = 2; rear <= 6; ++rear) {
            const auto z = -static_cast<float>(rear);
            addLine({-3.0f, -0.66f, z}, {3.0f, -0.66f, z}, grid);
        }
        for (int column = -3; column <= 3; ++column) {
            const auto x = static_cast<float>(column);
            addLine({x, -0.66f, -1.0f}, {x, -0.66f, -6.0f}, grid);
        }
        addLine({-1.1f, -0.17f, -2.0f}, {1.1f, -0.17f, -2.0f}, {1.0f, 0.04f, 0.02f, 1.0f});
        addLine({0.0f, -0.66f, -2.0f}, {0.0f, 0.5f, -2.0f}, {0.06f, 1.0f, 0.32f, 1.0f});
        addLine({0.0f, -0.17f, -3.7f}, {0.0f, -0.17f, -1.2f}, {0.08f, 0.38f, 1.0f, 1.0f});
        return batch;
    }();
    return guides.vertices();
}

TriangleMaterials::TriangleMaterials(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                                     std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory)
{
    const auto nearMaterial = readVisualMaterial(resourceDirectory / "triangle-near.kmat");
    const auto farMaterial = readVisualMaterial(resourceDirectory / "triangle-far.kmat");
    const auto upload = [&](const VisualMaterial& material) {
        const auto file = resolveMaterialAlbedo(resourceDirectory, material);
        return std::make_unique<ColorTexture>(adapter, device, queue, queueFamily, file);
    };
    colors_ = {nearMaterial.baseColorLinear, farMaterial.baseColorLinear};
    nearAlbedo_ = upload(nearMaterial);
    if (nearMaterial.albedoTexture != farMaterial.albedoTexture) {
        farAlbedo_ = upload(farMaterial);
    }
}

TriangleMaterials::~TriangleMaterials() = default;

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
                                   const std::filesystem::path& resourceDirectory, const TriangleMaterials* materials)
    : adapter_{adapter}, device_{device}, colorFormat_{colorFormat}, materials_{materials}
{
    requireMultisampling(adapter, colorFormat, colorUsage, samples_, "color");
    requireMultisampling(adapter, depthFormat, depthUsage, samples_, "depth");
    renderPass_ = createRenderPass(device, colorFormat, samples_, finalLayout);
    debugLines_ = std::make_unique<detail::DebugLinePass>(adapter, device, *renderPass_, samples_, resourceDirectory);
    if (!materials_) {
        return;
    }
    geometry_ = std::make_unique<detail::TriangleGeometry>(adapter, device, loadDemoMesh(resourceDirectory));

    constexpr auto imageType = vk::DescriptorType::eSampledImage;
    constexpr auto samplerType = vk::DescriptorType::eSampler;
    constexpr auto fragmentStage = vk::ShaderStageFlagBits::eFragment;
    const std::array materialBindings{vk::DescriptorSetLayoutBinding{0, imageType, 1, fragmentStage},
                                      vk::DescriptorSetLayoutBinding{1, samplerType, 1, fragmentStage}};
    materialLayout_ = device.createDescriptorSetLayoutUnique({{}, materialBindings});
    const std::array layouts{*materialLayout_, *materialLayout_};
    constexpr auto materialCount = static_cast<std::uint32_t>(layouts.size());
    const std::array materialSizes{vk::DescriptorPoolSize{imageType, materialCount},
                                   vk::DescriptorPoolSize{samplerType, materialCount}};
    materialPool_ = device.createDescriptorPoolUnique({{}, materialCount, materialSizes});
    const auto sets = device.allocateDescriptorSets({*materialPool_, layouts});
    const std::array albedos{materials_->nearAlbedo_.get(),
        materials_->farAlbedo_ ? materials_->farAlbedo_.get() : materials_->nearAlbedo_.get()};
    for (std::size_t i = 0; i < materialSets_.size(); ++i) {
        materialSets_[i] = sets[i];
        const vk::DescriptorImageInfo image{{}, albedos[i]->view(), vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo sampler{albedos[i]->sampler()};
        const std::array writes{vk::WriteDescriptorSet{sets[i], 0, 0, 1, imageType, &image},
                                vk::WriteDescriptorSet{sets[i], 1, 0, 1, samplerType, &sampler}};
        device.updateDescriptorSets(writes, {});
    }

    const vk::PushConstantRange constants{shaderStages, 0, sizeof(TrianglePushConstants)};
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, *materialLayout_, constants});
    const auto vertex = detail::loadShader(device, resourceDirectory, "triangle-lit.vs.spv");
    const auto fragment = detail::loadShader(device, resourceDirectory, "triangle-lit.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, "PSMain"}};
    const vk::VertexInputBindingDescription binding{0, sizeof(Vertex), vk::VertexInputRate::eVertex};
    const std::array attributes{
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, position)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, texcoord)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)}};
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

TriangleRenderer::~TriangleRenderer() = default;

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

void TriangleRenderer::record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent,
                              std::span<const DebugVertex> debugVertices) const
{
    const auto projection = perspectiveProjection(std::numbers::pi_v<float> / 3.0f,
        static_cast<float>(extent.width) / static_cast<float>(extent.height), 0.1f, 100.0f);
    record(commands, target, extent, projection, debugVertices);
}

void TriangleRenderer::record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent,
                              const std::array<float, 16>& clipFromWorld,
                              std::span<const DebugVertex> debugVertices) const
{
    const vk::Rect2D area{{0, 0}, extent};
    const std::array clear{
        vk::ClearValue{vk::ClearColorValue{std::array{0.019f, 0.025f, 0.04f, 1.0f}}},
        vk::ClearValue{}, // The resolve attachment is overwritten by the pass.
        vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}}};
    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                static_cast<float>(extent.height), 0.0f, 1.0f};
    debugLines_->recordUpload(commands, debugVertices);
    commands.beginRenderPass({*renderPass_, target, area, clear}, vk::SubpassContents::eInline);
    commands.setViewport(0, viewport);
    commands.setScissor(0, area);
    if (materials_) {
        commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
        commands.bindVertexBuffers(0, *geometry_->vertices.buffer, vk::DeviceSize{0});
        commands.bindIndexBuffer(*geometry_->indices.buffer, 0, vk::IndexType::eUint32);
        const auto draw = [&](std::size_t material, float cameraX, float cameraZ) {
            constexpr Float4 lightDirectionAndAmbient{0.6f, 0.0f, 0.8f, 0.2f};
            const TrianglePushConstants constants{clipFromWorld, {cameraX, 0.0f, cameraZ, 0.0f},
                                                  materials_->colors_[material], lightDirectionAndAmbient};
            commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout_, 0, materialSets_[material], {});
            commands.pushConstants(*pipelineLayout_, shaderStages, 0,
                                   static_cast<std::uint32_t>(sizeof(constants)), &constants);
            // Each demonstration instance uses one material for all its primitives.
            for (const auto& primitive : geometry_->primitives) {
                commands.drawIndexed(primitive.indexCount, 1, primitive.firstIndex, 0, 0);
            }
        };
        // Draw the near triangle first so its overlap with the far triangle exercises depth testing.
        draw(0, -0.22f, -1.65f);
        draw(1, 0.24f, -2.40f);
    }
    debugLines_->draw(commands, clipFromWorld, static_cast<std::uint32_t>(debugVertices.size()));
    commands.endRenderPass();
}

} // namespace kinetik::rendering
