#pragma once

#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <filesystem>

namespace kinetik::rendering {

class ColorTexture final {
public:
    // Loads a 2D sRGB BasisLZ KTX2 and waits for its upload fence. The caller
    // provides exclusive host access to the graphics queue during construction.
    // Keep the device and texture alive until all sampling commands finish.
    ColorTexture(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                 std::uint32_t queueFamily, const std::filesystem::path& file);
    ColorTexture(const ColorTexture&) = delete;
    ColorTexture& operator=(const ColorTexture&) = delete;

    [[nodiscard]] vk::ImageView view() const noexcept { return *view_; }
    [[nodiscard]] vk::Sampler sampler() const noexcept { return *sampler_; }

private:
    vk::UniqueDeviceMemory memory_;
    vk::UniqueImage image_;
    vk::UniqueImageView view_;
    vk::UniqueSampler sampler_;
};

} // namespace kinetik::rendering
