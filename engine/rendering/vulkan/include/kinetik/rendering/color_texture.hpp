#pragma once

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <vector>

namespace kinetik::rendering {

enum class TextureTransfer { srgb, linear };

namespace detail {

struct SceneMemoryBudget;

struct TextureMipUpload {
    std::vector<vk::BufferImageCopy> regions;
    std::size_t stagingBytes{};
};

// Validate a decoded 2D RGBA8 KTX2 chain, including levels omitted on the GPU.
// Offsets are in bytes, indexed from the largest mip. Throws on malformed
// layout or when no stored level fits the requested edge in texels.
[[nodiscard]] TextureMipUpload planTextureUpload(vk::Extent2D base, std::span<const std::size_t> offsets,
                                                 std::size_t decodedBytes, std::uint32_t maxTextureEdge);

} // namespace detail

class ColorTexture final {
public:
    // Loads a 2D KTX2 and waits for its upload fence. The caller provides
    // exclusive host access to the graphics queue during construction.
    // Keep the device and texture alive until all sampling commands finish.
    // The file overload loads sRGB BasisLZ. The span overload borrows already
    // verified asset bytes for the call and checks the KTX2 structure and
    // transfer. It accepts sRGB BasisLZ or linear UASTC according to the role.
    // maxTextureEdge limits only GPU and staging dimensions, in texels.
    // An optional allocation budget is borrowed only during construction.
    // Exhaustion throws std::length_error before allocating the image memory.
    // The decode budget and decodedBytes() always include the full CPU chain.
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, const std::filesystem::path& file);
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, std::span<const std::byte> bytes, TextureTransfer transfer,
                 std::size_t decodedByteBudget = std::numeric_limits<std::size_t>::max(),
                 std::uint32_t maxTextureEdge = std::numeric_limits<std::uint32_t>::max(),
                 detail::SceneMemoryBudget* budget = nullptr);
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, const std::array<std::byte, 4>& texel);
    ColorTexture(const ColorTexture&) = delete;
    ColorTexture& operator=(const ColorTexture&) = delete;

    [[nodiscard]] vk::ImageView view() const noexcept { return *view_; }
    [[nodiscard]] vk::Sampler sampler() const noexcept { return *sampler_; }
    [[nodiscard]] std::size_t decodedBytes() const noexcept { return decodedBytes_; }

private:
    void upload(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue, std::uint32_t queueFamily,
                vk::Format format, vk::Extent3D extent, std::span<const vk::BufferImageCopy> regions,
                std::span<const std::byte> bytes, detail::SceneMemoryBudget* budget = nullptr);
    vk::UniqueDeviceMemory memory_;
    vk::UniqueImage image_;
    vk::UniqueImageView view_;
    vk::UniqueSampler sampler_;
    std::size_t decodedBytes_{};
};

} // namespace kinetik::rendering
