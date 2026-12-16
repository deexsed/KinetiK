#pragma once

#include "../https/client.hpp"

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/strict_json.hpp>

namespace kinetik::client {

inline serialization::detail::Json readObject(const std::filesystem::path& file)
{
    const auto bytes = core::readBoundedFile(file, 2, 4096);
    if (!bytes) throw std::runtime_error{"Metadata unavailable"};
    return serialization::detail::parseDocument(*bytes, "release metadata");
}

// Requires a live https::CurlRuntime. Parsing the origin opens no connection.
inline std::string readServiceOrigin(const std::filesystem::path& root)
{
    const auto config = readObject(root / "service.json");
    serialization::detail::requireFields(config, {"origin"}, "service");
    const auto origin = config.at("origin").get<std::string>();
    if (origin.contains('\0')) throw std::invalid_argument{"Invalid service origin"};
    (void)https::endpoint(origin.c_str(), "/");
    return origin;
}

} // namespace kinetik::client
