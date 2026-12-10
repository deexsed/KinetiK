#include <kinetik/core/hex.hpp>
#include <kinetik/core/uuid.hpp>

#include <stdexcept>

namespace kinetik::core {

Uuid parseUuid(std::string_view text)
{
    if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
        throw std::runtime_error{"Invalid UUID layout"};
    }
    Uuid uuid{};
    std::size_t offset = 0;
    for (auto& byte : uuid) {
        if (offset == 8 || offset == 13 || offset == 18 || offset == 23) {
            ++offset;
        }
        const auto high = detail::hexDigits.find(text[offset]);
        const auto low = detail::hexDigits.find(text[offset + 1]);
        if (high == std::string_view::npos || low == std::string_view::npos) {
            throw std::runtime_error{"UUID must use lowercase hexadecimal"};
        }
        byte = static_cast<std::byte>((high << 4) | low);
        offset += 2;
    }
    if (uuid == Uuid{}) {
        throw std::runtime_error{"UUID must be nonzero"};
    }
    return uuid;
}

std::string uuidString(const Uuid& uuid)
{
    auto text = lowercaseHex(uuid);
    for (const auto index : {20, 16, 12, 8}) {
        text.insert(index, 1, '-');
    }
    return text;
}

} // namespace kinetik::core
