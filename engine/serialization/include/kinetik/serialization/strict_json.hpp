#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kinetik::serialization::detail {

using Json = nlohmann::json;
inline constexpr int maxJsonDepth = 16;

inline void requireFields(const Json& value, std::initializer_list<std::string_view> fields, std::string_view context)
{
    if (!value.is_object() || value.size() != fields.size() ||
        !std::ranges::all_of(fields, [&](std::string_view field) { return value.contains(field); })) {
        throw std::runtime_error{"Invalid fields in " + std::string{context}};
    }
}

inline Json parseDocument(std::span<const std::byte> bytes, std::string_view name)
{
    if (bytes.empty() || std::ranges::contains(bytes, std::byte{0})) {
        throw std::runtime_error{std::string{name} + " JSON contains a NUL byte"};
    }
    std::vector<std::set<std::string>> objectKeys;
    const auto* first = reinterpret_cast<const char*>(bytes.data());
    try {
        return Json::parse(first, first + bytes.size(), [&](int depth, Json::parse_event_t event, Json& token) {
            if (depth > maxJsonDepth) {
                throw std::runtime_error{std::string{name} + " JSON nesting exceeds the depth limit"};
            }
            switch (event) {
            case Json::parse_event_t::object_start:
                objectKeys.emplace_back();
                break;
            case Json::parse_event_t::object_end:
                objectKeys.pop_back();
                break;
            case Json::parse_event_t::key:
                if (!objectKeys.back().insert(token.get_ref<const std::string&>()).second) {
                    throw std::runtime_error{"Duplicate key in " + std::string{name} + " JSON"};
                }
                break;
            default:
                break;
            }
            return true;
        });
    } catch (const Json::exception&) {
        throw std::runtime_error{"Invalid UTF-8 JSON in " + std::string{name}};
    }
}

} // namespace kinetik::serialization::detail
