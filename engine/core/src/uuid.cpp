#include <kinetik/core/uuid.hpp>

namespace kinetik::core {

std::string uuidString(const Uuid& uuid)
{
    auto text = lowercaseHex(uuid);
    for (const auto index : {20, 16, 12, 8}) {
        text.insert(index, 1, '-');
    }
    return text;
}

} // namespace kinetik::core
