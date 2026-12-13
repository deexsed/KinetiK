#pragma once

#include <kinetik/rendering/pipeline_cache.hpp>

#include <kinetik/world/surface_finish.hpp>

#include <QImage>
#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace kinetik::forge {
struct CompiledGltfModel;
}

// Render-thread only. The renderer borrows the cache, device and graphics queue.
// Keep them alive through destruction and serialize host access to the queue.
class ThumbnailRenderer final {
public:
    static constexpr int edge = 128;

    ThumbnailRenderer(vk::PhysicalDevice adapter, kinetik::rendering::PipelineCache& cache, vk::Queue queue,
                      std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory);
    ~ThumbnailRenderer();
    ThumbnailRenderer(const ThumbnailRenderer&) = delete;
    ThumbnailRenderer& operator=(const ThumbnailRenderer&) = delete;

    // Submits one job. A weak reference identifies reusable GPU geometry
    // between consecutive material variants without retaining the CPU model.
    // False means no submission was made. Start only when busy() is false.
    [[nodiscard]] bool start(const std::shared_ptr<const kinetik::forge::CompiledGltfModel>& model,
                             std::optional<kinetik::world::SurfaceFinish> finish) noexcept;
    [[nodiscard]] bool busy() const noexcept;

    // Never waits. No value means idle or pending. A null image means failure.
    [[nodiscard]] std::optional<QImage> poll() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
