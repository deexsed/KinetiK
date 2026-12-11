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
