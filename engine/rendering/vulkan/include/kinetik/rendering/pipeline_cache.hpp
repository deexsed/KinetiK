#pragma once

#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <utility>

namespace kinetik::rendering {

// Render-thread only. Borrows the Vulkan 1.3 device, which must outlive the cache
// and all pipelines created through it. Vulkan allocation and creation errors propagate.
class PipelineCache final {
public:
    explicit PipelineCache(vk::Device device)
        : device_{device}, cache_{device.createPipelineCacheUnique({})}
    {}

    PipelineCache(const PipelineCache&) = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;

    [[nodiscard]] vk::Device device() const noexcept { return device_; }

    // The input chain is borrowed for the call and must not already contain feedback.
    [[nodiscard]] vk::UniquePipeline create(vk::GraphicsPipelineCreateInfo info)
    {
        vk::PipelineCreationFeedback feedback{};
        const vk::PipelineCreationFeedbackCreateInfo report{&feedback, 0, nullptr, info.pNext};
        info.pNext = &report;
        auto pipeline = device_.createGraphicsPipelineUnique(*cache_, info);
        ++created_;
        if (feedback.flags & vk::PipelineCreationFeedbackFlagBits::eValid) {
            ++reported_;
            if (feedback.flags & vk::PipelineCreationFeedbackFlagBits::eApplicationPipelineCacheHit) {
                ++hits_;
            }
        }
        return std::move(pipeline.value);
    }

    // Cumulative counts for this device cache. Drivers can omit feedback.
    [[nodiscard]] std::uint64_t created() const noexcept { return created_; }
    [[nodiscard]] std::uint64_t reported() const noexcept { return reported_; }
    [[nodiscard]] std::uint64_t hits() const noexcept { return hits_; }

private:
    vk::Device device_;
    vk::UniquePipelineCache cache_;
    std::uint64_t created_{};
    std::uint64_t reported_{};
    std::uint64_t hits_{};
};

} // namespace kinetik::rendering
