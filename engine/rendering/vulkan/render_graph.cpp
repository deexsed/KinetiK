#include "render_graph.hpp"

#include <initializer_list>
#include <stdexcept>

namespace kinetik::rendering::detail {
namespace {

using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
using Layout = vk::ImageLayout;
using Store = vk::AttachmentStoreOp;
using Load = vk::AttachmentLoadOp;

enum class Write { color, resolve, depth };
enum class Read { discard, input, sampled, transfer, present, overlay };

struct Image {
    std::uint32_t producer;
    Write write;
    vk::Format format;
    vk::SampleCountFlagBits samples;
    Load load;
    Read read;
    std::uint32_t consumer = VK_SUBPASS_EXTERNAL;
};

Read outputRead(FrameOutput output)
{
    switch (output) {
    case FrameOutput::overlay: return Read::overlay;
    case FrameOutput::present: return Read::present;
    case FrameOutput::sample: return Read::sampled;
    case FrameOutput::transfer: return Read::transfer;
    }
    throw std::invalid_argument{"Invalid frame output"};
}

// Coalesce hazards with the same endpoints. Only input attachments have a
// framebuffer-local dependency. PCF and external consumers can read any texel.
void connect(RenderGraph& graph, std::uint32_t from, std::uint32_t to,
             vk::PipelineStageFlags src, vk::PipelineStageFlags dst,
             vk::AccessFlags writes, vk::AccessFlags reads)
{
    for (auto& edge : graph.dependencies) {
        if (edge.srcSubpass == from && edge.dstSubpass == to) {
            edge.srcStageMask |= src;
            edge.dstStageMask |= dst;
            edge.srcAccessMask |= writes;
            edge.dstAccessMask |= reads;
            return;
        }
    }
    vk::DependencyFlags flags{};
    if (from != VK_SUBPASS_EXTERNAL && to != VK_SUBPASS_EXTERNAL) flags = vk::DependencyFlagBits::eByRegion;
    graph.dependencies.emplace_back(from, to, src, dst, writes, reads, flags);
}

RenderGraph compile(std::uint32_t passCount, std::initializer_list<Image> images)
{
    RenderGraph graph;
    graph.passes.resize(passCount);
    for (const auto& image : images) {
        const auto index = static_cast<std::uint32_t>(graph.attachments.size());
        const auto producer = image.producer;
        auto& pass = graph.passes.at(producer);
        const bool depth = image.write == Write::depth;
        const auto layout = depth ? Layout::eDepthStencilAttachmentOptimal : Layout::eColorAttachmentOptimal;
        auto& target = depth ? pass.depth : image.write == Write::resolve ? pass.resolve : pass.color;
        if (target.attachment != VK_ATTACHMENT_UNUSED) throw std::logic_error{"Duplicate attachment writer"};
        target = vk::AttachmentReference{index, layout};
        const auto stages = depth ? Stage::eEarlyFragmentTests | Stage::eLateFragmentTests
                                  : vk::PipelineStageFlags{Stage::eColorAttachmentOutput};
        const auto write = depth ? Access::eDepthStencilAttachmentWrite : Access::eColorAttachmentWrite;
        const auto access = write | (depth ? Access::eDepthStencilAttachmentRead : Access::eColorAttachmentRead);
        auto final = layout;
        auto store = Store::eStore;
        vk::PipelineStageFlags reader{};
        vk::AccessFlags read{};
        switch (image.read) {
        case Read::discard:
            store = Store::eDontCare;
            break;
        case Read::overlay:
            final = Layout::eColorAttachmentOptimal;
            reader = Stage::eColorAttachmentOutput;
            read = Access::eColorAttachmentRead | Access::eColorAttachmentWrite;
            break;
        case Read::present:
            // Acquisition and presentation are synchronized by the swapchain semaphores.
            final = Layout::ePresentSrcKHR;
            break;
        case Read::sampled:
            final = depth ? Layout::eDepthStencilReadOnlyOptimal : Layout::eShaderReadOnlyOptimal;
            reader = Stage::eFragmentShader;
            read = Access::eShaderRead;
            break;
        case Read::transfer:
            final = Layout::eTransferSrcOptimal;
            reader = Stage::eTransfer;
            read = Access::eTransferRead;
            break;
        case Read::input: {
            if (image.consumer != producer + 1 || image.consumer >= passCount)
                throw std::logic_error{"Input must follow its producer"};
            auto& input = graph.passes[image.consumer].input;
            if (input.attachment != VK_ATTACHMENT_UNUSED) throw std::logic_error{"Duplicate subpass input"};
            final = Layout::eShaderReadOnlyOptimal;
            input = vk::AttachmentReference{index, final};
            // No implicit write after the last input read.
            store = Store::eNone;
            reader = Stage::eFragmentShader;
            read = Access::eInputAttachmentRead;
            break;
        }
        }
        graph.attachments.emplace_back(vk::AttachmentDescriptionFlags{}, image.format, image.samples, image.load,
                                       store, Load::eDontCare, Store::eDontCare, Layout::eUndefined, final);
        // Before discarding the old contents, wait for the previous writer and
        // any reader. The writer can be the last use if a receiver was culled.
        connect(graph, VK_SUBPASS_EXTERNAL, producer, stages | reader, stages, write | read, access);
        if (reader) {
            auto destination = reader;
            auto destinationAccess = read;
            if (image.read == Read::input) {
                destination |= Stage::eColorAttachmentOutput;
                destinationAccess |= Access::eColorAttachmentWrite;
            }
            connect(graph, producer, image.consumer, stages, destination, write, destinationAccess);
        }
    }
    return graph;
}

} // namespace

RenderGraph sceneGraph(vk::Format format, vk::SampleCountFlagBits samples, FrameOutput output)
{
    constexpr auto single = vk::SampleCountFlagBits::e1;
    return compile(2, {
        {0, Write::color, hdrFormat, samples, Load::eClear, Read::discard},
        {0, Write::resolve, hdrFormat, single, Load::eDontCare, Read::input, 1},
        {0, Write::depth, depthFormat, samples, Load::eClear, Read::discard},
        {1, Write::color, format, single, Load::eDontCare, outputRead(output)}});
}

RenderGraph shadowGraph()
{
    return compile(1, {{0, Write::depth, depthFormat, vk::SampleCountFlagBits::e1, Load::eClear, Read::sampled}});
}

vk::UniqueRenderPass RenderGraph::create(vk::Device device) const
{
    std::vector<vk::SubpassDescription> descriptions;
    for (const auto& pass : passes) {
        auto& desc = descriptions.emplace_back();
        desc.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
        if (pass.color.attachment != VK_ATTACHMENT_UNUSED) desc.setColorAttachments(pass.color);
        if (pass.depth.attachment != VK_ATTACHMENT_UNUSED) desc.pDepthStencilAttachment = &pass.depth;
        if (pass.resolve.attachment != VK_ATTACHMENT_UNUSED) desc.pResolveAttachments = &pass.resolve;
        if (pass.input.attachment != VK_ATTACHMENT_UNUSED) desc.setInputAttachments(pass.input);
    }
    return device.createRenderPassUnique({{}, attachments, descriptions, dependencies});
}

} // namespace kinetik::rendering::detail
