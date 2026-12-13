add_library(kinetik-forge-content-cache STATIC content_cache.cpp)
target_include_directories(kinetik-forge-content-cache PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kinetik-forge-content-cache PRIVATE kinetik-core BLAKE3::blake3)

add_executable(kinetik-forge-map main.cpp map_collision.cpp visual_cache.cpp)
target_link_libraries(kinetik-forge-map PRIVATE
    kinetik-box-geometry kinetik-collision-format kinetik-scene-format kinetik-kpak
    kinetik-forge-gltf kinetik-forge-registry kinetik-forge-texture kinetik-forge-content-cache)

if(BUILD_TESTING)
    add_executable(kinetik-forge-content-cache-tests "${PROJECT_SOURCE_DIR}/tests/assets/forge_content_cache_check.cpp")
    target_sources(kinetik-forge-content-cache-tests PRIVATE visual_cache.cpp)
    target_include_directories(kinetik-forge-content-cache-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_link_libraries(kinetik-forge-content-cache-tests PRIVATE
        kinetik-forge-content-cache kinetik-core kinetik-map-package kinetik-mesh-format)
    add_test(NAME forge.content-cache COMMAND kinetik-forge-content-cache-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
    set_tests_properties(forge.content-cache PROPERTIES TIMEOUT 20)
endif()
