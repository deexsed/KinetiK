include(FetchContent)
if(BUILD_TESTING)
    add_executable(kinetik-frame-window-tests ../../tests/alpha/frame_window.cpp)
    target_include_directories(kinetik-frame-window-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-frame-window-tests PRIVATE kinetik-vulkan)
    add_test(NAME game.frame-window COMMAND kinetik-frame-window-tests)
    add_executable(kinetik-queue-tests ../../tests/alpha/join_queue.cpp)
    target_include_directories(kinetik-queue-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-queue-tests PRIVATE kinetik-core kinetik-session-limits
        kinetik-release-verify kinetik-strict-json CURL::libcurl)
    target_compile_definitions(kinetik-queue-tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_test(NAME game.join-queue COMMAND kinetik-queue-tests)
    set_tests_properties(game.join-queue PROPERTIES TIMEOUT 10)
    add_executable(kinetik-crash-tests ../../tests/alpha/crash_recorder.cpp)
    target_link_libraries(kinetik-crash-tests PRIVATE kinetik-core kinetik-session-limits
        kinetik-release-verify kinetik-strict-json CURL::libcurl)
    target_include_directories(kinetik-crash-tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(kinetik-crash-tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    add_test(NAME game.crash-report COMMAND "${CMAKE_COMMAND}" "-DPROBE=$<TARGET_FILE:kinetik-crash-tests>"
        -P "${PROJECT_SOURCE_DIR}/tests/alpha/check_crash.cmake")
endif()
# Use the native Windows certificate implementation and only HTTPS.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_STATIC_LIBS ON)
set(BUILD_CURL_EXE OFF)
set(BUILD_TESTING OFF)
set(BUILD_EXAMPLES OFF)
set(BUILD_LIBCURL_DOCS OFF)
set(BUILD_MISC_DOCS OFF)
set(ENABLE_CURL_MANUAL OFF)
set(HTTP_ONLY ON)
set(ENABLE_UNICODE ON)
set(CURL_USE_SCHANNEL ON)
set(CURL_USE_OPENSSL OFF)
set(CURL_ZLIB OFF)
set(CURL_BROTLI OFF)
set(CURL_ZSTD OFF)
set(CURL_USE_LIBPSL OFF)
set(USE_LIBIDN2 OFF)
set(USE_NGHTTP2 OFF)
set(CURL_DISABLE_LDAP ON)
set(CURL_DISABLE_LDAPS ON)
FetchContent_Declare(alpha_curl URL https://curl.se/download/curl-8.14.1.tar.xz
    URL_HASH SHA256=f4619a1e2474c4bbfedc88a7c2191209c8334b48fa1f4e53fd584cc12e9120dd
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE SYSTEM EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(alpha_curl)

# Publisher preflight uses the same origin parser and protocol as the game.
add_executable(kinetik-check-client ../../tools/distribution/check_client.cpp)
target_include_directories(kinetik-check-client PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(kinetik-check-client PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(kinetik-check-client PRIVATE kinetik-release-verify CURL::libcurl
    kinetik-kpak kinetik-strict-json kinetik-session-limits kinetik-core)

add_executable(KinetiK WIN32 main.cpp login.rc ../sandbox/vulkan_main.cpp ../sandbox/match_hud.cpp)
target_include_directories(KinetiK PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(KinetiK PRIVATE KINETIK_NETWORK_RUNTIME KINETIK_ALPHA_CLIENT
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(KinetiK PRIVATE kinetik-release-verify CURL::libcurl kinetik-strict-json
    kinetik-network-client kinetik-game-modes kinetik-vulkan kinetik-rendering-camera kinetik-core
    kinetik-audio kinetik-kpak kinetik-destruction-state kinetik-mesh-format SDL3::SDL3-static)
