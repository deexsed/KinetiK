#pragma once

#include <string_view>

namespace kinetik::core
{

// The returned view refers to immutable storage for the lifetime of the process.
[[nodiscard]] std::string_view version() noexcept;

}
