# LZ4 1.10.0, only the BSD-2-Clause block codec.
FetchContent_Declare(kinetik_lz4
    URL https://codeload.github.com/lz4/lz4/tar.gz/ebb370ca83af193212df4dcbadcc5d87bc0de2f0
    URL_HASH SHA256=eb1a93e934d4fd29df6e2061ba0bf447568561764d758f4a5662c0e29370ffa9
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(kinetik_lz4)
add_library(kinetik-lz4 STATIC "${kinetik_lz4_SOURCE_DIR}/lib/lz4.c")
target_include_directories(kinetik-lz4 SYSTEM PUBLIC "${kinetik_lz4_SOURCE_DIR}/lib")

# Zstandard 1.5.7, BSD-3-Clause. No CLI, legacy frames or worker pool.
FetchContent_Declare(kinetik_zstd
    URL https://codeload.github.com/facebook/zstd/tar.gz/f8745da6ff1ad1e7bab384bd1f9d742439278e99
    URL_HASH SHA256=4b0bd1f0cfb25e61b9103c35f27395530ff5b4c0d2513a00fd745849e85ea52c
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SOURCE_SUBDIR build/cmake
    SYSTEM)
block(SCOPE_FOR VARIABLES)
    set(ZSTD_BUILD_PROGRAMS OFF)
    set(ZSTD_BUILD_SHARED OFF)
    set(ZSTD_BUILD_STATIC ON)
    set(ZSTD_BUILD_TESTS OFF)
    set(ZSTD_LEGACY_SUPPORT OFF)
    set(ZSTD_MULTITHREAD_SUPPORT OFF)
    FetchContent_MakeAvailable(kinetik_zstd)
    set_property(DIRECTORY "${kinetik_zstd_SOURCE_DIR}/build/cmake" PROPERTY EXCLUDE_FROM_ALL ON)
endblock()
