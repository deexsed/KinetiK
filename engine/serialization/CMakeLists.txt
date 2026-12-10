include(FetchContent)

set(BLAKE3_SIMD_TYPE none CACHE STRING "BLAKE3 backend for the collision prototype")
FetchContent_Declare(blake3
    GIT_REPOSITORY https://github.com/BLAKE3-team/BLAKE3.git
    GIT_TAG df610ddc3b93841ffc59a87e3da659a15910eb46 # 1.8.2
    SOURCE_SUBDIR c
    SYSTEM)
FetchContent_MakeAvailable(blake3)
set_property(DIRECTORY "${blake3_SOURCE_DIR}/c" PROPERTY EXCLUDE_FROM_ALL ON)

add_library(kinetik-collision-format STATIC collision_asset.cpp)
target_include_directories(kinetik-collision-format PUBLIC include)
target_link_libraries(kinetik-collision-format PUBLIC kinetik-core PRIVATE BLAKE3::blake3)

add_library(kinetik-triangle-mesh-format STATIC EXCLUDE_FROM_ALL triangle_mesh.cpp)
target_include_directories(kinetik-triangle-mesh-format PUBLIC include)
