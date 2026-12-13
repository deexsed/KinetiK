#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace kinetik::sandbox {

// Rows run from top to bottom. Bit 4 is the leftmost pixel in each row.
[[nodiscard]] constexpr std::array<std::uint8_t, 7> hudGlyph(char c) noexcept
{
    switch (c) {
    case '0': return {0b01110, 0b11011, 0b11011, 0b11011, 0b11011, 0b11011, 0b01110};
    case '1': return {0b00110, 0b01110, 0b00110, 0b00110, 0b00110, 0b00110, 0b01111};
    case '2': return {0b01110, 0b11011, 0b00011, 0b00110, 0b01100, 0b11000, 0b11111};
    case '3': return {0b11110, 0b00011, 0b00011, 0b01110, 0b00011, 0b00011, 0b11110};
    case '4': return {0b00011, 0b00111, 0b01111, 0b11011, 0b11111, 0b00011, 0b00011};
    case '5': return {0b11111, 0b11000, 0b11000, 0b11110, 0b00011, 0b00011, 0b11110};
    case '6': return {0b01111, 0b11000, 0b11000, 0b11110, 0b11011, 0b11011, 0b01110};
    case '7': return {0b11111, 0b00011, 0b00011, 0b00110, 0b01100, 0b01100, 0b01100};
    case '8': return {0b01110, 0b11011, 0b11011, 0b01110, 0b11011, 0b11011, 0b01110};
    case '9': return {0b01110, 0b11011, 0b11011, 0b01111, 0b00011, 0b00011, 0b11110};
    case 'A': return {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001};
    case 'B': return {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110};
    case 'C': return {0b01111, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b01111};
    case 'D': return {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110};
    case 'E': return {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111};
    case 'F': return {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000};
    case 'G': return {0b01111, 0b10000, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111};
    case 'H': return {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001};
    case 'I': return {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110};
    case 'J': return {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100};
    case 'K': return {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001};
    case 'L': return {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111};
    case 'M': return {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001};
    case 'N': return {0b10001, 0b11001, 0b11001, 0b10101, 0b10011, 0b10011, 0b10001};
    case 'O': return {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110};
    case 'P': return {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000};
    case 'Q': return {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101};
    case 'R': return {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001};
    case 'S': return {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110};
    case 'T': return {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100};
    case 'U': return {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110};
    case 'V': return {0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b01010, 0b00100};
    case 'W': return {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b11011, 0b10001};
    case 'X': return {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001};
    case 'Y': return {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100};
    case 'Z': return {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111};
    case ':': return {0b00000, 0b00110, 0b00110, 0b00000, 0b00110, 0b00110, 0b00000};
    case ' ': return {};
    case '.': return {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00110, 0b00110};
    case '-': return {0b00000, 0b00000, 0b00000, 0b01110, 0b00000, 0b00000, 0b00000};
    case '/': return {0b00001, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b10000};
    case '%': return {0b11001, 0b11001, 0b00010, 0b00100, 0b01000, 0b10011, 0b10011};
    default:  return {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b00000, 0b00100}; // '?'
    }
}

static_assert([] {
    constexpr std::string_view characters = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ: .-/%?";
    for (const auto c : characters) {
        const auto glyph = hudGlyph(c);
        if ((glyph == std::array<std::uint8_t, 7>{}) != (c == ' ')) {
            return false;
        }
        for (const auto row : glyph) {
            if (row > 0b11111) {
                return false;
            }
        }
        for (const auto other : characters) {
            if (c != other && glyph == hudGlyph(other)) {
                return false;
            }
        }
    }
    return hudGlyph('\0') == hudGlyph('?') && hudGlyph('\n') == hudGlyph('?');
}());

} // namespace kinetik::sandbox
