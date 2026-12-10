#pragma once

#include <vulkan/vulkan.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace kinetik::rendering::detail {

inline vk::UniqueShaderModule loadShader(vk::Device device, const std::filesystem::path& resourceDirectory,
                                         const char* fileName)
{
    std::ifstream file{resourceDirectory / fileName, std::ios::binary | std::ios::ate};
    const std::streamoff size = file.tellg();
    constexpr std::streamoff wordSize = sizeof(std::uint32_t);
    if (size < 5 * wordSize || size % wordSize != 0 || size > 1024 * 1024) {
        throw std::runtime_error{std::string{"Cannot read SPIR-V module or size is invalid: "} + fileName};
    }
    std::vector<std::uint32_t> words(static_cast<std::size_t>(size / wordSize));
    if (!file.seekg(0) || !file.read(reinterpret_cast<char*>(words.data()), size) ||
        words.front() != 0x07230203u) {
        throw std::runtime_error{std::string{"Invalid SPIR-V file: "} + fileName};
    }
    return device.createShaderModuleUnique({{}, words});
}

} // namespace kinetik::rendering::detail
