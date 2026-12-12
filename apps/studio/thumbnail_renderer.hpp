#pragma once

#include <QImage>
#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace kinetik::forge {
struct CompiledGltfModel;
}

// Render-thread only. The renderer borrows the device and graphics queue.
// Keep them alive through destruction and serialize host access to the queue.
class ThumbnailRenderer final {
public:
    static constexpr int edge = 128;

    ThumbnailRenderer(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                      std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory);
    ~ThumbnailRenderer();
    ThumbnailRenderer(const ThumbnailRenderer&) = delete;
    ThumbnailRenderer& operator=(const ThumbnailRenderer&) = delete;

    // Uploads a mesh, borrows model only for the call, and submits one job.
    // False means no submission was made. Start only when busy() is false.
    [[nodiscard]] bool start(const kinetik::forge::CompiledGltfModel& model) noexcept;
    [[nodiscard]] bool busy() const noexcept;

    // Never waits. No value means idle or pending. A null image means failure.
    [[nodiscard]] std::optional<QImage> poll() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
