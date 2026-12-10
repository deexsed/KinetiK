#include <kinetik/core/version.hpp>

namespace kinetik::core
{

std::string_view version() noexcept
{
    return KINETIK_VERSION;
}

}
