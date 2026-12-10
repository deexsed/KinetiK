cmake_minimum_required(VERSION 3.25)

project(KinetiK VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "KinetiK requires a 64-bit toolchain")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC"
       OR NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        message(FATAL_ERROR "Windows Sandbox requires MSVC x64")
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
        message(FATAL_ERROR "Linux Server requires x86-64")
    endif()
else()
    message(FATAL_ERROR "Supported targets: Windows x86-64 and Linux x86-64")
endif()

option(KINETIK_SANITIZERS "Enable Linux address and undefined-behavior sanitizers" OFF)
if(KINETIK_SANITIZERS)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux"
       OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        message(FATAL_ERROR "Sanitizers require Linux with GCC or Clang")
    endif()

    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined -fno-pie)
    add_link_options(-fsanitize=address,undefined -no-pie)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
option(KINETIK_TRACY "Enable local, on-demand Tracy profiling" OFF)
option(KINETIK_NETWORK_SPIKE "Build the direct UDP prototype" OFF)
if(KINETIK_TRACY)
    include(cmake/Tracy.cmake)
endif()

add_subdirectory(engine/core)
add_subdirectory(engine/serialization)

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    add_subdirectory(tools/forge/collision)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests/physics)
    add_subdirectory(tests/collision)
    add_subdirectory(tests/vehicle)
    if(KINETIK_NETWORK_SPIKE)
        add_subdirectory(tests/network)
    endif()
elseif(KINETIK_NETWORK_SPIKE)
    message(FATAL_ERROR "The direct UDP prototype requires BUILD_TESTING")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    option(KINETIK_VULKAN_SPIKE "Build the Windows SDL3/Vulkan prototype" OFF)
    if(KINETIK_VULKAN_SPIKE)
        find_package(Vulkan 1.4.363 EXACT REQUIRED COMPONENTS dxc)
        add_subdirectory(tools/forge/mesh)
        add_subdirectory(engine/rendering/vulkan)
        add_subdirectory(tools/forge/bundle)
    endif()
    add_subdirectory(apps/sandbox)
else()
    add_subdirectory(apps/server)
endif()
