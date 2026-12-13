#pragma once

#include <vulkan/vulkan.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace kinetik::rendering::detail {

// Local to a single upload transaction. A failed transaction discards the
// counters along with its RAII resources and never changes the live totals.
struct SceneMemoryBudget {
    vk::DeviceSize bytes;
    std::uint32_t allocations;

    void reserve(vk::DeviceSize size)
    {
        if (size > bytes) throw std::length_error{"Scene exceeds the Vulkan memory byte limit"};
        if (!allocations) throw std::length_error{"Scene exceeds the Vulkan allocation count limit"};
        bytes -= size;
        --allocations;
    }
};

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
    HostBuffer(vk::PhysicalDevice adapter, vk::Device device, vk::BufferUsageFlags usage, vk::DeviceSize size,
               SceneMemoryBudget* budget = nullptr)
        : buffer{device.createBufferUnique({{}, size, usage})}
    {
        const auto requirements = device.getBufferMemoryRequirements(*buffer);
        if (budget) budget->reserve(requirements.size);
        memory = allocateMemory(adapter, device, requirements,
                                vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        device.bindBufferMemory(*buffer, *memory, 0);
    }

    HostBuffer(vk::PhysicalDevice adapter, vk::Device device, vk::BufferUsageFlags usage,
               const void* data, std::size_t size, SceneMemoryBudget* budget = nullptr)
        : HostBuffer{adapter, device, usage, size, budget}
    {
        std::memcpy(device.mapMemory(*memory, 0, size), data, size);
        device.unmapMemory(*memory);
    }

    HostBuffer(const HostBuffer&) = delete;
    HostBuffer& operator=(const HostBuffer&) = delete;
};

} // namespace kinetik::rendering::detail
