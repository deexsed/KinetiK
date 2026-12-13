#include "shadow_pass.hpp"

#include "host_buffer.hpp"
#include "shader_module.hpp"

#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <stdexcept>

namespace kinetik::rendering::detail {
namespace {

constexpr auto format = vk::Format::eD32Sfloat;
constexpr auto samples = vk::SampleCountFlagBits::e1;
constexpr auto readLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
constexpr auto usage = vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled;

void checkSupport(vk::PhysicalDevice adapter, std::uint32_t resolution)
{
    const auto features = adapter.getFormatProperties2<vk::FormatProperties2, vk::FormatProperties3>(format);
    if (!(features.get<vk::FormatProperties3>().optimalTilingFeatures &
          vk::FormatFeatureFlagBits2::eSampledImageDepthComparison)) {
        throw std::runtime_error{"D32 shadow comparison sampling is unavailable"};
    }
    const auto image = adapter.getImageFormatProperties(format, vk::ImageType::e2D, vk::ImageTiling::eOptimal, usage);
    const auto limits = adapter.getProperties().limits;
    const auto maximum = std::min({image.maxExtent.width, image.maxExtent.height, limits.maxFramebufferWidth,
                                   limits.maxFramebufferHeight, limits.maxViewportDimensions[0],
                                   limits.maxViewportDimensions[1]});
    if (!resolution || resolution > maximum) {
        throw std::invalid_argument{"Invalid shadow map resolution"};
    }
}

vk::UniqueRenderPass createDepthPass(vk::Device device)
{
    const vk::AttachmentDescription depth{{}, format, samples, vk::AttachmentLoadOp::eClear,
        vk::AttachmentStoreOp::eStore, vk::AttachmentLoadOp::eDontCare, vk::AttachmentStoreOp::eDontCare,
        vk::ImageLayout::eUndefined, readLayout};
    const vk::AttachmentReference reference{0, vk::ImageLayout::eDepthStencilAttachmentOptimal};
    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.pDepthStencilAttachment = &reference;
    constexpr auto tests = vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests;
    constexpr auto shader = vk::PipelineStageFlagBits::eFragmentShader;
    constexpr auto read = vk::AccessFlagBits::eShaderRead;
    constexpr auto write = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    // Global dependencies: a receiver may sample any shadow texel. The next
    // clear also waits for the previous store if no receiver was visible.
    const std::array dependencies{
        vk::SubpassDependency{VK_SUBPASS_EXTERNAL, 0, shader | tests, tests, read | write,
                              write | vk::AccessFlagBits::eDepthStencilAttachmentRead},
        vk::SubpassDependency{0, VK_SUBPASS_EXTERNAL, tests, shader, write, read}};
    return device.createRenderPassUnique({{}, depth, subpass, dependencies});
}

} // namespace

ShadowPass::ShadowPass(vk::PhysicalDevice adapter, PipelineCache& cache, const std::filesystem::path& resourceDirectory,
                       std::uint32_t resolution, vk::DescriptorSetLayout materialLayout)
    : extent_{resolution, resolution}
{
    const auto device = cache.device();
    checkSupport(adapter, resolution);
    image_ = device.createImageUnique({{}, vk::ImageType::e2D, format, {resolution, resolution, 1}, 1, 1,
                                       samples, vk::ImageTiling::eOptimal, usage});
    memory_ = allocateMemory(adapter, device, device.getImageMemoryRequirements(*image_),
                             vk::MemoryPropertyFlagBits::eDeviceLocal);
    device.bindImageMemory(*image_, *memory_, 0);
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    view_ = device.createImageViewUnique({{}, *image_, vk::ImageViewType::e2D, format, {}, range});
    vk::SamplerCreateInfo sampler{};
    sampler.minFilter = sampler.magFilter = vk::Filter::eNearest;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = vk::SamplerAddressMode::eClampToBorder;
    sampler.borderColor = vk::BorderColor::eFloatOpaqueWhite;
    sampler.compareEnable = true;
    sampler.compareOp = vk::CompareOp::eLessOrEqual;
    sampler_ = device.createSamplerUnique(sampler);

    constexpr auto texture = vk::DescriptorType::eSampledImage;
    constexpr auto comparison = vk::DescriptorType::eSampler;
    constexpr auto fragment = vk::ShaderStageFlagBits::eFragment;
    const std::array descriptors{vk::DescriptorSetLayoutBinding{0, texture, 1, fragment},
                                 vk::DescriptorSetLayoutBinding{1, comparison, 1, fragment}};
    layout_ = device.createDescriptorSetLayoutUnique({{}, descriptors});
    const std::array sizes{vk::DescriptorPoolSize{texture, 1}, vk::DescriptorPoolSize{comparison, 1}};
    pool_ = device.createDescriptorPoolUnique({{}, 1, sizes});
    set_ = device.allocateDescriptorSets({*pool_, *layout_}).front();
    const vk::DescriptorImageInfo depthImage{{}, *view_, readLayout};
    const vk::DescriptorImageInfo depthSampler{*sampler_};
    const std::array writes{vk::WriteDescriptorSet{set_, 0, 0, 1, texture, &depthImage},
                            vk::WriteDescriptorSet{set_, 1, 0, 1, comparison, &depthSampler}};
    device.updateDescriptorSets(writes, {});

    pass_ = createDepthPass(device);
    framebuffer_ = device.createFramebufferUnique({{}, *pass_, *view_, resolution, resolution, 1});
    pipelineLayout_ = device.createPipelineLayoutUnique({{}, materialLayout});
    const auto vertex = loadShader(device, resourceDirectory, "shadow.vs.spv");
    const vk::PipelineShaderStageCreateInfo stage{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"};
    using serialization::MeshVertex;
    const std::array bindings{
        vk::VertexInputBindingDescription{0, sizeof(MeshVertex), vk::VertexInputRate::eVertex},
        vk::VertexInputBindingDescription{1, instanceStride, vk::VertexInputRate::eInstance}};
    std::array<vk::VertexInputAttributeDescription, 6> attributes{};
    attributes[0] = {0, 0, vk::Format::eR32G32B32Sfloat, offsetof(MeshVertex, position)};
    for (std::uint32_t i = 0; i < 4; ++i) {
        attributes[i + 1] = {i + 1, 1, vk::Format::eR32G32B32A32Sfloat, lightMatrixOffset + i * 16};
    }
    attributes[5] = {5, 0, vk::Format::eR32G32Sfloat, offsetof(MeshVertex, texcoord)};
    const auto opaqueAttributes = std::span{attributes}.first(5);
    const vk::PipelineVertexInputStateCreateInfo input{{}, bindings, opaqueAttributes};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{}, vk::PrimitiveTopology::eTriangleList};
    const auto side = static_cast<float>(resolution);
    const vk::Viewport viewport{0, 0, side, side, 0, 1};
    const vk::Rect2D scissor{{}, extent_};
    const vk::PipelineViewportStateCreateInfo viewportState{{}, viewport, scissor};
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.lineWidth = 1.0f;
    raster.depthBiasEnable = true;
    raster.depthBiasConstantFactor = 1.25f;
    raster.depthBiasSlopeFactor = 1.75f;
    const vk::PipelineMultisampleStateCreateInfo multisample{{}, samples};
    const vk::PipelineDepthStencilStateCreateInfo depth{{}, true, true, vk::CompareOp::eLess};
    pipeline_ = cache.create({{}, stage, &input, &assembly, nullptr, &viewportState, &raster,
             &multisample, &depth, nullptr, nullptr, *pipelineLayout_, *pass_});
    const auto maskVertex = loadShader(device, resourceDirectory, "shadow-mask.vs.spv");
    const auto maskFragment = loadShader(device, resourceDirectory, "shadow-mask.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *maskVertex, "VSMask"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *maskFragment, "PSMask"}};
    const vk::PipelineVertexInputStateCreateInfo maskedInput{{}, bindings, attributes};
    maskedPipeline_ = cache.create({{}, stages, &maskedInput, &assembly, nullptr, &viewportState, &raster,
                                    &multisample, &depth, nullptr, nullptr, *pipelineLayout_, *pass_});
}

void ShadowPass::begin(vk::CommandBuffer commands) const
{
    const vk::ClearValue clear{vk::ClearDepthStencilValue{1.0f, 0}};
    commands.beginRenderPass({*pass_, *framebuffer_, {{}, extent_}, clear}, vk::SubpassContents::eInline);
    bindCaster(commands, {});
}

void ShadowPass::bindCaster(vk::CommandBuffer commands, vk::DescriptorSet mask) const
{
    constexpr auto point = vk::PipelineBindPoint::eGraphics;
    commands.bindPipeline(point, mask ? *maskedPipeline_ : *pipeline_);
    if (mask) {
        commands.bindDescriptorSets(point, *pipelineLayout_, 0, mask, {});
    }
}

void ShadowPass::end(vk::CommandBuffer commands) const
{
    commands.endRenderPass();
}

} // namespace kinetik::rendering::detail
