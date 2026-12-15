#include "nickname.hpp"

#include <unicode/uchar.h>
#include <unicode/unorm2.h>
#include <unicode/utf8.h>
#include <unicode/utf16.h>

#include <array>
#include <stdexcept>

namespace kinetik::backend {

bool validNickname(std::string_view name)
{
    constexpr int maxBytes = 64;
    if (name.empty() || name.size() > maxBytes) return false;
    std::array<UChar, maxBytes> units{};
    int length = 0;
    int count = 0;
    bool separator = true;
    bool letter = false;
    const int bytes = static_cast<int>(name.size());
    for (int offset = 0; offset < bytes;) {
        UChar32 c;
        U8_NEXT(name.data(), offset, bytes, c);
        if (c < 0 || ++count > 24 || u_hasBinaryProperty(c, UCHAR_DEFAULT_IGNORABLE_CODE_POINT) ||
            u_hasBinaryProperty(c, UCHAR_EXTENDED_PICTOGRAPHIC)) return false;

        // Disallow punctuation, symbols, isolated accents, emoji sequences,
        // invisible controls, leading/trailing or repeated spaces.
        const auto type = u_charType(c);
        if (c == ' ') {
            if (separator) return false;
            separator = true;
        } else if (u_isalpha(c) || u_isdigit(c)) {
            letter |= u_isalpha(c);
            separator = false;
        } else if (separator || (type != U_NON_SPACING_MARK && type != U_COMBINING_SPACING_MARK)) {
            return false;
        }
        // Valid UTF-8 never expands to more UTF-16 units than its byte length.
        U16_APPEND_UNSAFE(units.data(), length, c);
    }
    if (count < 2 || separator || !letter) return false;
    if (name.size() == 2 && (name[0] == 'x' || name[0] == 'X') && (name[1] == 'd' || name[1] == 'D')) return false;
    UErrorCode error = U_ZERO_ERROR;
    const auto* nfc = unorm2_getNFCInstance(&error);
    if (U_FAILURE(error)) throw std::runtime_error{"Cannot load Unicode normalization data"};
    const bool canonical = unorm2_isNormalized(nfc, units.data(), length, &error);
    if (U_FAILURE(error)) throw std::runtime_error{"Cannot validate Unicode name"};
    return canonical;
}

bool validPassword(std::string_view password) noexcept
{
    if (password.size() < 15 || password.size() > 512) return false;
    int count = 0;
    bool nonSpace = false;
    const int bytes = static_cast<int>(password.size());
    for (int offset = 0; offset < bytes;) {
        UChar32 c;
        U8_NEXT(password.data(), offset, bytes, c);
        if (c <= 0 || ++count > 128) return false;
        nonSpace |= !u_isUWhiteSpace(c);
    }
    return count >= 15 && nonSpace;
}

} // namespace kinetik::backend
