include(FetchContent)
FetchContent_Declare(cgltf
    URL https://codeload.github.com/jkuhlmann/cgltf/tar.gz/85cd62382dfea638278962690cf515023f33ed00
    URL_HASH SHA256=793aba47e4bbe7a1a4c5822313e0b187c07cdb0a610d1ff65dcbd0619e90a65b
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(cgltf)

# meshoptimizer 0.25 (MIT), offline mesh processing only.
FetchContent_Declare(meshoptimizer
    URL https://codeload.github.com/zeux/meshoptimizer/tar.gz/6daea4695c48338363b08022d2fb15deaef6ac09
    URL_HASH SHA256=2b82cd0a414cfe239ce59bfd1a5ec5769030ae736be8098f3a58c2b5ba6644ad
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
block(SCOPE_FOR VARIABLES)
    set(MESHOPT_INSTALL OFF)
    FetchContent_MakeAvailable(meshoptimizer)
endblock()

add_library(kinetik-forge-gltf STATIC gltf_mesh.cpp)
target_include_directories(kinetik-forge-gltf PUBLIC include)
target_include_directories(kinetik-forge-gltf SYSTEM PRIVATE "${cgltf_SOURCE_DIR}")
target_link_libraries(kinetik-forge-gltf PUBLIC kinetik-mesh-format
    PRIVATE kinetik-core nlohmann_json::nlohmann_json meshoptimizer)

add_executable(kinetik-forge-mesh main.cpp)
target_link_libraries(kinetik-forge-mesh PRIVATE kinetik-forge-gltf)

if(BUILD_TESTING)
    string(SHA256 mesh_test_directory "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME assets.forge-mesh-unicode COMMAND "${CMAKE_COMMAND}"
        "-DFORGE=$<TARGET_FILE:kinetik-forge-mesh>"
        "-DSOURCE=${PROJECT_SOURCE_DIR}/tests/assets/triangle.gltf"
        "-DTEST_DIRECTORY=${PROJECT_SOURCE_DIR}/temp/forge-mesh/${mesh_test_directory}"
        -P "${PROJECT_SOURCE_DIR}/tests/assets/forge_mesh_unicode.cmake")
    add_executable(kinetik-gltf-snapshot-check gltf_snapshot_check.cpp)
    target_link_libraries(kinetik-gltf-snapshot-check PRIVATE kinetik-forge-gltf)
    add_test(NAME assets.gltf-snapshot COMMAND kinetik-gltf-snapshot-check
        "${PROJECT_SOURCE_DIR}/tests/assets/triangle-albedo.png"
        "${PROJECT_SOURCE_DIR}/temp/forge-mesh/${mesh_test_directory}/snapshot")
endif()

if(KINETIK_VULKAN_SPIKE)
    set(KINETIK_CLIENT_SPIKE_RESOURCES "${PROJECT_BINARY_DIR}/phase1-client" CACHE INTERNAL
        "Directory holding the Windows client resource spike output")
    set(mesh_output "${KINETIK_CLIENT_SPIKE_RESOURCES}/triangle.kmesh")
    set(mesh_source_root "${PROJECT_SOURCE_DIR}/tests/assets")
    add_custom_command(
        OUTPUT "${mesh_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}"
        COMMAND kinetik-forge-mesh "${mesh_source_root}" triangle.gltf "${mesh_output}"
        DEPENDS kinetik-forge-mesh "${mesh_source_root}/triangle.gltf"
        VERBATIM)
    add_custom_target(kinetik-triangle-mesh DEPENDS "${mesh_output}")
endif()
