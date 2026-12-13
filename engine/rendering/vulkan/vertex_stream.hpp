#pragma once

#include "host_buffer.hpp"

#include <algorithm>
#include <span>

namespace kinetik::rendering::detail {

// Upload and draw in submission order on the same graphics queue.
struct VertexStream {
    vk::UniqueDeviceMemory memory;
    vk::UniqueBuffer buffer;
    vk::DeviceSize capacity;

    VertexStream(vk::PhysicalDevice adapter, vk::Device device, vk::DeviceSize bufferSize)
        : capacity{bufferSize}
    {
        constexpr auto usage = vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eVertexBuffer;
        buffer = device.createBufferUnique({{}, bufferSize, usage});
        memory = allocateMemory(adapter, device, device.getBufferMemoryRequirements(*buffer),
                                vk::MemoryPropertyFlagBits::eDeviceLocal);
        device.bindBufferMemory(*buffer, *memory, 0);
    }

    void upload(vk::CommandBuffer commands, std::span<const std::byte> data) const
    {
        if (data.empty() || data.size() > capacity || data.size() % 4 != 0) {
            throw std::invalid_argument{"Invalid vertex stream upload size"};
        }
        constexpr auto vertexStage = vk::PipelineStageFlagBits::eVertexInput;
        constexpr auto transferStage = vk::PipelineStageFlagBits::eTransfer;
        constexpr auto vertexRead = vk::AccessFlagBits::eVertexAttributeRead;
        constexpr auto transferWrite = vk::AccessFlagBits::eTransferWrite;
        const auto bytes = data.size();
        const vk::BufferMemoryBarrier beforeCopy{vertexRead | transferWrite, transferWrite,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *buffer, 0, bytes};
        commands.pipelineBarrier(vertexStage | transferStage, transferStage, {}, {}, beforeCopy, {});
        // vkCmdUpdateBuffer accepts at most 64 KiB per call, in whole 32-bit words.
        constexpr std::size_t chunkBytes = 65'536;
        for (std::size_t offset = 0; offset < bytes; offset += chunkBytes) {
            commands.updateBuffer(*buffer, offset, std::min(bytes - offset, chunkBytes), data.data() + offset);
        }
        const vk::BufferMemoryBarrier afterCopy{transferWrite, vertexRead,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *buffer, 0, bytes};
        commands.pipelineBarrier(transferStage, vertexStage, {}, {}, afterCopy, {});
    }
};

} // namespace kinetik::rendering::detail
