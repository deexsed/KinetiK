#include <kinetik/rendering/vulkan_validation.hpp>

#include <cstdio>
#include <stdexcept>

namespace kinetik::rendering {

VulkanValidation::VulkanValidation(vk::Instance instance) : instance_{instance}
{
    const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        instance.getProcAddr("vkCreateDebugUtilsMessengerEXT"));
    destroy_ = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        instance.getProcAddr("vkDestroyDebugUtilsMessengerEXT"));
    const VkDebugUtilsMessengerCreateInfoEXT info{
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, nullptr, 0,
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        report, &errors_};
    if (!create || !destroy_ || create(instance_, &info, nullptr, &messenger_) != VK_SUCCESS) {
        throw std::runtime_error{"Cannot activate Vulkan debug messenger"};
    }
}

VulkanValidation::~VulkanValidation()
{
    destroy_(instance_, messenger_, nullptr);
}

unsigned VulkanValidation::errors() const
{
    return errors_.load(std::memory_order_relaxed);
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanValidation::report(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* message, void* data)
{
    if (severity == VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        static_cast<std::atomic_uint*>(data)->fetch_add(1, std::memory_order_relaxed);
    }
    std::fprintf(stderr, "Vulkan %s: %s\n",
                 severity == VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error" : "warning",
                 message->pMessage);
    return VK_FALSE;
}

} // namespace kinetik::rendering
