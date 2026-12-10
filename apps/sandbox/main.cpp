#include <kinetik/core/version.hpp>

#include <cstdlib>
#include <iostream>

int main()
{
    std::cout << "KinetiK Sandbox " << kinetik::core::version() << std::endl;
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
}
