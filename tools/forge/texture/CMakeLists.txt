include(FetchContent)

FetchContent_Declare(ktx_software
    URL https://codeload.github.com/KhronosGroup/KTX-Software/tar.gz/4d6fc70eaf62ad0558e63e8d97eb9766118327a6
    URL_HASH SHA256=4d0a3c4470c67e0f1544d2a92f379dc919c9627a5c3fa5c4fcaf4c22324827f5
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
block(SCOPE_FOR VARIABLES)
    set(KTX_GIT_VERSION_FULL v4.4.2)
    set(KTX_FEATURE_TESTS OFF)
    set(KTX_FEATURE_TOOLS ON)
    set(KTX_FEATURE_GL_UPLOAD OFF)
    set(KTX_FEATURE_VK_UPLOAD OFF)
    set(KTX_FEATURE_ETC_UNPACK OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_CXX_STANDARD 17)
    # KTX 4.4.2 registers legacy CLI tests whenever its tools are enabled.
    set(BUILD_TESTING OFF)
    set(CMAKE_TESTING_ENABLED OFF)
    FetchContent_MakeAvailable(ktx_software)
    set_property(DIRECTORY "${ktx_software_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)
endblock()
FetchContent_GetProperties(ktx_software SOURCE_DIR ktx_source_directory)

# KTX also embeds an older copy of Zstd. Link the same codec as KPAK.
set_source_files_properties("${ktx_source_directory}/external/basisu/zstd/zstd.c"
    TARGET_DIRECTORY ktx PROPERTIES HEADER_FILE_ONLY ON)
foreach(library IN ITEMS ktx ktx_read)
    target_link_libraries(${library} PRIVATE "$<BUILD_INTERFACE:libzstd_static>")
endforeach()

add_library(kinetik-forge-texture STATIC src/gltf_texture.cpp src/gltf_visual.cpp)
target_include_directories(kinetik-forge-texture PUBLIC include)
target_include_directories(kinetik-forge-texture SYSTEM PRIVATE "${ktx_source_directory}/external/dfdutils")
target_link_libraries(kinetik-forge-texture PUBLIC kinetik-mesh-format
    PRIVATE kinetik-forge-gltf ktx windowscodecs ole32 shlwapi)

if(BUILD_TESTING)
    add_executable(kinetik-forge-gltf-texture-check "${PROJECT_SOURCE_DIR}/tests/assets/gltf_texture_check.cpp")
    target_include_directories(kinetik-forge-gltf-texture-check SYSTEM PRIVATE "${ktx_source_directory}/external/dfdutils")
    target_link_libraries(kinetik-forge-gltf-texture-check PRIVATE kinetik-forge-texture kinetik-forge-gltf
        nlohmann_json::nlohmann_json ktx windowscodecs ole32)
    string(SHA256 texture_test_directory "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME assets.gltf-texture COMMAND kinetik-forge-gltf-texture-check
        "${PROJECT_SOURCE_DIR}/tests/vehicle/assets/unit.gltf"
        "${PROJECT_SOURCE_DIR}/temp/forge-texture/${texture_test_directory}/Каналы ORM")
endif()

if(NOT KINETIK_VULKAN_SPIKE)
    return()
endif()

set(albedo_source "${PROJECT_SOURCE_DIR}/tests/assets/triangle-albedo.png")
set(albedo_output "${KINETIK_CLIENT_SPIKE_RESOURCES}/triangle-albedo.ktx2")
set(temporary_output "${albedo_output}.tmp")
add_custom_command(
    OUTPUT "${albedo_output}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}"
    COMMAND ktxtools create --format R8G8B8A8_SRGB --assign-tf srgb
            --encode basis-lz --threads 1 --generate-mipmap "${albedo_source}" "${temporary_output}"
    COMMAND ktxtools validate --gltf-basisu --warnings-as-errors "${temporary_output}"
    COMMAND "${CMAKE_COMMAND}" -E rename "${temporary_output}" "${albedo_output}"
    DEPENDS ktxtools "${albedo_source}"
    VERBATIM)
add_custom_target(kinetik-triangle-albedo DEPENDS "${albedo_output}")

if(BUILD_TESTING)
    add_test(NAME assets.triangle-albedo COMMAND ktxtools validate --gltf-basisu --warnings-as-errors "${albedo_output}")
endif()
