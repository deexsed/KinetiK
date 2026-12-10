#pragma once

#include <vulkan/vulkan.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace kinetik::rendering::detail {

inline vk::UniqueDeviceMemory allocateMemory(vk::PhysicalDevice adapter, vk::Device device,
                                              const vk::MemoryRequirements& requirements,
                                              vk::MemoryPropertyFlags flags)
{
    const auto properties = adapter.getMemoryProperties();
    for (std::uint32_t index = 0; index < properties.memoryTypeCount; ++index) {
        if ((requirements.memoryTypeBits & (1u << index)) &&
            (properties.memoryTypes[index].propertyFlags & flags) == flags) {
            return device.allocateMemoryUnique({requirements.size, index});
        }
    }
    throw std::runtime_error{"No Vulkan memory type meets the resource requirements"};
}

struct HostBuffer {
    vk::UniqueDeviceMemory memory;
    vk::UniqueBuffer buffer;

    HostBuffer(vk::PhysicalDevice adapter, vk::Device device, vk::BufferUsageFlags usage,
               const void* data, std::size_t size)
        : buffer{device.createBufferUnique({{}, size, usage})}
    {
        memory = allocateMemory(adapter, device, device.getBufferMemoryRequirements(*buffer),
                                vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        device.bindBufferMemory(*buffer, *memory, 0);
        std::memcpy(device.mapMemory(*memory, 0, size), data, size);
        device.unmapMemory(*memory);
    }

    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;
};

} // namespace kinetik::rendering::detail
