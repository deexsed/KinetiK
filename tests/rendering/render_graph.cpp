#include "render_graph.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>

namespace {

using kinetik::rendering::FrameOutput;
using kinetik::rendering::detail::sceneGraph;
using kinetik::rendering::detail::shadowGraph;
using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;

constexpr auto external = VK_SUBPASS_EXTERNAL;
constexpr auto depthStages = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
constexpr vk::PipelineStageFlags colorStage = Stage::eColorAttachmentOutput;
constexpr vk::PipelineStageFlags fragment = Stage::eFragmentShader;
constexpr vk::AccessFlags colorWrite = Access::eColorAttachmentWrite;
constexpr vk::AccessFlags depthWrite = Access::eDepthStencilAttachmentWrite;
constexpr vk::AccessFlags inputRead = Access::eInputAttachmentRead;
constexpr vk::AccessFlags shaderRead = Access::eShaderRead;
constexpr auto outputFormat = vk::Format::eB8G8R8A8Srgb;
constexpr auto samples = vk::SampleCountFlagBits::e4;

void require(bool passed, const char* message)
{
    if (!passed) {
        throw std::runtime_error{message};
    }
}

template <class Mask>
bool includes(Mask actual, Mask expected)
{
    return (actual & expected) == expected;
}

const vk::SubpassDependency& dependency(std::span<const vk::SubpassDependency> dependencies,
                                        std::uint32_t src, std::uint32_t dst)
{
    const auto edge = std::ranges::find_if(dependencies, [=](const auto& candidate) {
        return candidate.srcSubpass == src && candidate.dstSubpass == dst;
    });
    require(edge != dependencies.end(), "Required render graph dependency is missing");
    return *edge;
}

void checkScene(FrameOutput output, vk::ImageLayout finalLayout, vk::PipelineStageFlags consumerStage = {},
                vk::AccessFlags consumerAccess = {})
{
    const auto graph = sceneGraph(outputFormat, samples, output);
    require(graph.attachments.size() == 4, "Unexpected scene attachment count");
    require(graph.passes.size() == 2, "Expected scene geometry and tone-map passes");
    const auto& geometry = graph.passes[0];
    const auto& toneMap = graph.passes[1];
    require(geometry.color.attachment == 0 && geometry.resolve.attachment == 1 && geometry.depth.attachment == 2 &&
                toneMap.input.attachment == 1 && toneMap.input.layout == vk::ImageLayout::eShaderReadOnlyOptimal &&
                toneMap.color.attachment == 3,
            "Scene attachments are wired to the wrong subpasses");
    const auto& msaa = graph.attachments[0];
    const auto& resolve = graph.attachments[1];
    const auto& depth = graph.attachments[2];
    const auto& target = graph.attachments[3];
    require(msaa.samples == samples && depth.samples == samples && resolve.samples == vk::SampleCountFlagBits::e1 &&
                target.samples == vk::SampleCountFlagBits::e1 && resolve.format == msaa.format,
            "Scene MSAA attachments cannot resolve into the tone-map input");
    require(std::ranges::all_of(graph.attachments, [](const auto& attachment) {
                return attachment.initialLayout == vk::ImageLayout::eUndefined;
            }),
            "Scene attachments unexpectedly preserve previous contents");
    require(resolve.finalLayout == vk::ImageLayout::eShaderReadOnlyOptimal &&
                resolve.storeOp == vk::AttachmentStoreOp::eNone,
            "HDR resolve must be readable by tone mapping without a store");
    require(target.format == outputFormat && target.finalLayout == finalLayout &&
                target.storeOp == vk::AttachmentStoreOp::eStore,
            "Scene output is not stored in the consumer's layout");

    const auto& reuseScene = dependency(graph.dependencies, external, 0);
    require(includes(reuseScene.srcStageMask, colorStage | depthStages | fragment) &&
                includes(reuseScene.srcAccessMask, colorWrite | depthWrite) &&
                includes(reuseScene.dstStageMask, colorStage | depthStages) &&
                includes(reuseScene.dstAccessMask, colorWrite | depthWrite),
            "Scene attachment reuse must follow previous writes and tone-map reads");
    const auto& tone = dependency(graph.dependencies, 0, 1);
    require(includes(tone.srcStageMask, colorStage) && includes(tone.srcAccessMask, colorWrite) &&
                includes(tone.dstStageMask, fragment) && includes(tone.dstAccessMask, inputRead) &&
                (tone.dependencyFlags & vk::DependencyFlagBits::eByRegion),
            "Tone mapping must see the framebuffer-local HDR resolve writes");
    const auto& reuseOutput = dependency(graph.dependencies, external, 1);
    require(includes(reuseOutput.srcStageMask, colorStage | consumerStage) &&
                includes(reuseOutput.srcAccessMask, colorWrite) &&
                includes(reuseOutput.dstStageMask, colorStage) && includes(reuseOutput.dstAccessMask, colorWrite) &&
                !(reuseOutput.dependencyFlags & vk::DependencyFlagBits::eByRegion),
            "Output transition must wait for acquire or a previous consumer");
    if (consumerStage) {
        const auto& exportOutput = dependency(graph.dependencies, 1, external);
        require(includes(exportOutput.srcStageMask, colorStage) && includes(exportOutput.srcAccessMask, colorWrite) &&
                    includes(exportOutput.dstStageMask, consumerStage) &&
                    includes(exportOutput.dstAccessMask, consumerAccess),
                "Output writes are not visible to the downstream consumer");
        require(!(exportOutput.dependencyFlags & vk::DependencyFlagBits::eByRegion),
                "An external consumer may read any output pixel");
    } else {
        require(std::ranges::none_of(graph.dependencies, [](const auto& edge) {
                    return edge.srcSubpass == 1 && edge.dstSubpass == external && edge.dstAccessMask;
                }),
                "Present output unexpectedly declares shader or transfer reads");
    }
}

void checkShadow()
{
    const auto graph = shadowGraph();
    require(graph.attachments.size() == 1, "Unexpected shadow attachment count");
    require(graph.passes.size() == 1 && graph.passes.front().depth.attachment == 0 &&
                graph.passes.front().depth.layout == vk::ImageLayout::eDepthStencilAttachmentOptimal,
            "Shadow pass has no writable depth attachment");
    const auto& map = graph.attachments.front();
    require(map.initialLayout == vk::ImageLayout::eUndefined &&
                map.finalLayout == vk::ImageLayout::eDepthStencilReadOnlyOptimal &&
                map.loadOp == vk::AttachmentLoadOp::eClear && map.storeOp == vk::AttachmentStoreOp::eStore,
            "Shadow pass must clear and export the depth map each time");
    const auto& reuse = dependency(graph.dependencies, external, 0);
    require(includes(reuse.srcStageMask, depthStages | fragment) &&
                includes(reuse.srcAccessMask, depthWrite) && includes(reuse.dstStageMask, depthStages) &&
                includes(reuse.dstAccessMask, depthWrite),
            "Shadow reuse must follow previous depth writes and fragment sampling");
    const auto& sample = dependency(graph.dependencies, 0, external);
    require(includes(sample.srcStageMask, depthStages) && includes(sample.srcAccessMask, depthWrite) &&
                includes(sample.dstStageMask, fragment) && includes(sample.dstAccessMask, shaderRead),
            "Shadow depth writes are not visible to the receiving fragments");
    require(std::ranges::none_of(graph.dependencies, [](const auto& edge) {
                return static_cast<bool>(edge.dependencyFlags & vk::DependencyFlagBits::eByRegion);
            }),
            "Shadow sampling must synchronize globally");
}

void checkInvalidOutput()
{
    try {
        static_cast<void>(sceneGraph(outputFormat, samples, static_cast<FrameOutput>(0xff)));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Unknown frame output was accepted"};
}

} // namespace

int main() try
{
    checkScene(FrameOutput::overlay, vk::ImageLayout::eColorAttachmentOptimal, Stage::eColorAttachmentOutput,
               Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
    checkScene(FrameOutput::present, vk::ImageLayout::ePresentSrcKHR);
    checkScene(FrameOutput::sample, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eFragmentShader,
               Access::eShaderRead);
    checkScene(FrameOutput::transfer, vk::ImageLayout::eTransferSrcOptimal, Stage::eTransfer,
               Access::eTransferRead);
    checkShadow();
    checkInvalidOutput();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
