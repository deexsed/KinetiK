include(FetchContent)

FetchContent_Declare(flatbuffers
    URL https://codeload.github.com/google/flatbuffers/tar.gz/7e163021e59cca4f8e1e35a7c828b5c6b7915953
    URL_HASH SHA256=4236c5d22309abeac2384d3800febcc8d60423e8cb2f573abfa8f798352c4536
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
block(SCOPE_FOR VARIABLES)
    set(FLATBUFFERS_BUILD_TESTS OFF)
    set(FLATBUFFERS_BUILD_FLATLIB OFF)
    set(FLATBUFFERS_BUILD_FLATC ON)
    set(FLATBUFFERS_INSTALL OFF)
    FetchContent_MakeAvailable(flatbuffers)
endblock()

set(schema "${CMAKE_CURRENT_SOURCE_DIR}/visual_material.fbs")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/visual_material_generated.h")
add_custom_command(
    OUTPUT "${generated}"
    COMMAND flatc --cpp --cpp-std c++17 -o "${CMAKE_CURRENT_BINARY_DIR}" "${schema}"
    DEPENDS flatc "${schema}"
    VERBATIM)

add_library(kinetik-visual-material STATIC visual_material.cpp "${generated}")
target_include_directories(kinetik-visual-material
    PUBLIC ../include
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(kinetik-visual-material PRIVATE kinetik-core FlatBuffers::FlatBuffers)
