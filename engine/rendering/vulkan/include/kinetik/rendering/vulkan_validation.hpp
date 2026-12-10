#pragma once

#include <vulkan/vulkan.hpp>

#include <atomic>

namespace kinetik::rendering {

// The caller enables VK_EXT_debug_utils and keeps the instance alive.
class VulkanValidation final {
public:
    explicit VulkanValidation(vk::Instance instance);
    ~VulkanValidation();
    VulkanValidation(const VulkanValidation&) = delete;
    VulkanValidation& operator=(const VulkanValidation&) = delete;

    [[nodiscard]] unsigned errors() const;

private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL report(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void* data);

    VkInstance instance_{};
    VkDebugUtilsMessengerEXT messenger_{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_{};
    std::atomic_uint errors_{0};
};

} // namespace kinetik::rendering
