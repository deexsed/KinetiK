include(FetchContent)

set(JSON_BuildTests OFF)
set(JSON_Install OFF)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(nlohmann_json)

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

include(${PROJECT_SOURCE_DIR}/cmake/FlatBuffers.cmake)
set(map_schema "${CMAKE_CURRENT_SOURCE_DIR}/map_package.fbs")
set(map_generated "${CMAKE_CURRENT_BINARY_DIR}/map_package_generated.h")
add_custom_command(
    OUTPUT "${map_generated}"
    COMMAND flatc --cpp --cpp-std c++17 -o "${CMAKE_CURRENT_BINARY_DIR}" "${map_schema}"
    DEPENDS flatc "${map_schema}"
    VERBATIM)
add_library(kinetik-map-package STATIC map_package.cpp map_world.cpp "${map_generated}")
target_include_directories(kinetik-map-package PUBLIC include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(kinetik-map-package PUBLIC kinetik-collision-format kinetik-world
    PRIVATE FlatBuffers::FlatBuffers BLAKE3::blake3)

include(compression.cmake)
add_library(kinetik-kpak STATIC kpak.cpp)
target_include_directories(kinetik-kpak PUBLIC include)
target_link_libraries(kinetik-kpak PUBLIC kinetik-map-package PRIVATE kinetik-lz4 libzstd_static)

add_library(kinetik-destruction-state STATIC destruction_state.cpp)
target_include_directories(kinetik-destruction-state PUBLIC include)
target_link_libraries(kinetik-destruction-state PUBLIC kinetik-map-package)

add_library(kinetik-mesh-format STATIC EXCLUDE_FROM_ALL mesh.cpp)
target_include_directories(kinetik-mesh-format PUBLIC include)

if(BUILD_TESTING)
    add_executable(kinetik-kpak-check "${PROJECT_SOURCE_DIR}/tests/scene/kpak_check.cpp")
    target_link_libraries(kinetik-kpak-check PRIVATE kinetik-kpak)
    if(WIN32)
        string(SHA256 kpak_test_id "${CMAKE_CURRENT_BINARY_DIR}")
        set(kpak_test_root "${PROJECT_SOURCE_DIR}/temp/kpak/${kpak_test_id}")
    else()
        # The Linux toolchain mounts the source tree read-only.
        set(kpak_test_root "${CMAKE_CURRENT_BINARY_DIR}/temp/kpak")
    endif()
    add_test(NAME assets.kpak COMMAND kinetik-kpak-check "${kpak_test_root}")
    set_tests_properties(assets.kpak PROPERTIES TIMEOUT 60)

    add_executable(kinetik-mesh-format-check "${PROJECT_SOURCE_DIR}/tests/assets/mesh_format_check.cpp")
    target_link_libraries(kinetik-mesh-format-check PRIVATE kinetik-mesh-format)
    add_test(NAME assets.mesh-format COMMAND kinetik-mesh-format-check)
endif()

add_library(kinetik-scene-format STATIC scene.cpp project.cpp)
target_include_directories(kinetik-scene-format PUBLIC include)
target_link_libraries(kinetik-scene-format PUBLIC kinetik-world PRIVATE kinetik-core nlohmann_json::nlohmann_json)
