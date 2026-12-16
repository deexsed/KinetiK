#pragma once

#include "internal.hpp"

#include <array>
#include <fstream>

namespace kinetik::distribution {

// The mirror can ignore Range and send the complete object instead.
inline std::uint64_t responseOffset(unsigned status, std::wstring_view range,
                                    std::uint64_t requested, std::uint64_t bytes)
{
    if (status == 200) return 0;
    require(status == 206 && requested && requested < bytes, "Unexpected HTTP response");
    require(range == L"bytes " + std::to_wstring(requested) + L"-" + std::to_wstring(bytes - 1) + L"/" +
                         std::to_wstring(bytes), "Unexpected HTTP range");
    return requested;
}

// Both mirrors retain a short prefix for the next attempt. Never treat an
// early EOF as a complete object with a bad digest.
inline bool writeObject(const fs::path& destination, std::uint64_t bytes, std::uint64_t start, auto&& read)
{
    require(start < bytes, "Invalid object offset");
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(destination, std::ios::binary | (start ? std::ios::app : std::ios::trunc));
    std::array<char, 65536> block;
    auto remaining = bytes - start;
    while (const auto count = read(std::span{block})) {
        require(count <= remaining, "Response exceeds declared size");
        output.write(block.data(), static_cast<std::streamsize>(count));
        remaining -= count;
    }
    output.close();
    require(!remaining, "Object transfer interrupted");
    return start != 0;
}

} // namespace kinetik::distribution
