#pragma once

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>

namespace kinetik::rendering {

enum class TextureTransfer { srgb, linear };

class ColorTexture final {
public:
    // Loads a 2D KTX2 and waits for its upload fence. The caller provides
    // exclusive host access to the graphics queue during construction.
    // Keep the device and texture alive until all sampling commands finish.
    // The file overload loads sRGB BasisLZ. The span overload borrows already
    // verified asset bytes for the call and checks the KTX2 structure and
    // transfer. It accepts sRGB BasisLZ or linear UASTC according to the role.
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, const std::filesystem::path& file);
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, std::span<const std::byte> bytes, TextureTransfer transfer,
                 std::size_t decodedByteBudget = std::numeric_limits<std::size_t>::max());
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
                std::span<const std::byte> bytes);
    vk::UniqueDeviceMemory memory_;
    vk::UniqueImage image_;
    vk::UniqueImageView view_;
    vk::UniqueSampler sampler_;
    std::size_t decodedBytes_{};
};

} // namespace kinetik::rendering
