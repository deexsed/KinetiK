#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace kinetik::core {

// Nonempty UTF-8 without controls or line separators. The caller owns the byte budget.
[[nodiscard]] inline bool validLabel(std::string_view name, std::size_t maxBytes) noexcept
{
    if (name.empty() || name.size() > maxBytes) {
        return false;
    }
    for (std::size_t i = 0; i < name.size();) {
        const auto lead = static_cast<unsigned char>(name[i++]);
        std::uint32_t codePoint = lead;
        std::uint32_t minimum = 0;
        std::size_t continuationCount = 0;
        if (lead >= 0xc2 && lead <= 0xdf) {
            codePoint = lead & 0x1f;
            minimum = 0x80;
            continuationCount = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            codePoint = lead & 0x0f;
            minimum = 0x800;
            continuationCount = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            codePoint = lead & 0x07;
            minimum = 0x10000;
            continuationCount = 3;
        } else if (lead >= 0x80) {
            return false;
        }
        if (continuationCount > name.size() - i) {
            return false;
        }
        for (std::size_t j = 0; j < continuationCount; ++j) {
            const auto next = static_cast<unsigned char>(name[i++]);
            if ((next & 0xc0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3f);
        }
        if (codePoint < minimum || codePoint > 0x10ffff || (codePoint >= 0xd800 && codePoint <= 0xdfff) ||
            codePoint < 0x20 || (codePoint >= 0x7f && codePoint <= 0x9f) ||
            codePoint == 0x2028 || codePoint == 0x2029) {
            return false;
        }
    }
    return true;
}

} // namespace kinetik::core
