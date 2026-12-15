include(FetchContent)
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

add_executable(KinetiK WIN32 main.cpp login.rc ../sandbox/vulkan_main.cpp ../sandbox/match_hud.cpp)
target_include_directories(KinetiK PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(KinetiK PRIVATE KINETIK_NETWORK_RUNTIME KINETIK_ALPHA_CLIENT
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(KinetiK PRIVATE kinetik-release-verify CURL::libcurl kinetik-strict-json
    kinetik-network-client kinetik-game-modes kinetik-vulkan kinetik-rendering-camera kinetik-core
    kinetik-audio kinetik-kpak kinetik-destruction-state kinetik-mesh-format SDL3::SDL3-static)
