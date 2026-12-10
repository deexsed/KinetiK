#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetik::serialization::detail {

[[nodiscard]] constexpr std::array<std::byte, 4> encodeU32(std::uint32_t value)
{
    std::array<std::byte, 4> bytes{};
    for (unsigned index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<std::byte>((value >> (8 * index)) & 0xffu);
    }
    return bytes;
}

[[nodiscard]] constexpr std::uint32_t decodeU32(std::span<const std::byte, 4> bytes)
{
    std::uint32_t value = 0;
    for (unsigned index = 0; index < bytes.size(); ++index) {
        value |= std::to_integer<std::uint32_t>(bytes[index]) << (8 * index);
    }
    return value;
}

} // namespace kinetik::serialization::detail
