add_executable(kinetik-sandbox main.cpp)
target_link_libraries(kinetik-sandbox PRIVATE kinetik-core)

if(BUILD_TESTING)
    add_test(NAME sandbox.startup COMMAND kinetik-sandbox)
    set_tests_properties(sandbox.startup PROPERTIES TIMEOUT 10)
endif()

if(KINETIK_VULKAN_SPIKE)
    include(FetchContent)
    set(SDL_STATIC ON)
    set(SDL_SHARED OFF)
    set(SDL_AUDIO OFF)
    set(SDL_RENDER OFF)
    set(SDL_GPU OFF)
    set(SDL_TEST_LIBRARY OFF)
    FetchContent_Declare(sdl
        URL https://codeload.github.com/libsdl-org/SDL/tar.gz/4efb4a0d95e8187a77f2574d197e6843e483c5bf
        URL_HASH SHA256=712c9ca459f1becf42fd141c5544f0ddb88050187430716049ea0c5d2cfb375e
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE
        SYSTEM)
    FetchContent_MakeAvailable(sdl)

    add_executable(kinetik-sandbox-vulkan vulkan_main.cpp)
    if(KINETIK_NETWORK_RUNTIME)
        target_sources(kinetik-sandbox-vulkan PRIVATE match_hud.cpp)
        target_compile_definitions(kinetik-sandbox-vulkan PRIVATE KINETIK_NETWORK_RUNTIME)
        target_link_libraries(kinetik-sandbox-vulkan PRIVATE kinetik-network-client kinetik-game-modes)
        if(BUILD_TESTING)
            add_executable(kinetik-network-scene-tests match_hud.cpp "${PROJECT_SOURCE_DIR}/tests/network/network_scene_tests.cpp")
            target_include_directories(kinetik-network-scene-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
            target_link_libraries(kinetik-network-scene-tests PRIVATE kinetik-vulkan kinetik-replication kinetik-game-modes)
            add_test(NAME network.scene COMMAND kinetik-network-scene-tests)
        endif()
    endif()
    target_link_libraries(kinetik-sandbox-vulkan PRIVATE kinetik-vulkan kinetik-rendering-camera kinetik-core kinetik-audio
        kinetik-kpak kinetik-destruction-state kinetik-mesh-format SDL3::SDL3-static)
    if(KINETIK_TRACY)
        target_link_libraries(kinetik-sandbox-vulkan PRIVATE Tracy::TracyClient)
    endif()
endif()
