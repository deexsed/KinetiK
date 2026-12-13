include(FetchContent)
# miniaudio 0.11.26, MIT-0. Build only the single-header implementation.
FetchContent_Declare(miniaudio
    URL https://codeload.github.com/mackron/miniaudio/tar.gz/877ea4a7c2601c7b0f2a44e83dfac42e6470fea6
    URL_HASH SHA256=b142cefa199ec27cfe77c5da7514d4a82fdc208444dd0abef947efeada14b60d
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SOURCE_SUBDIR kinetik-header-only)
FetchContent_MakeAvailable(miniaudio)

add_library(kinetik-miniaudio STATIC src/miniaudio.c)
target_include_directories(kinetik-miniaudio SYSTEM PUBLIC "${miniaudio_SOURCE_DIR}")
target_compile_definitions(kinetik-miniaudio PUBLIC
    MA_NO_ENCODING MA_NO_FLAC MA_NO_MP3 MA_NO_GENERATION)
if(WIN32)
    target_compile_definitions(kinetik-miniaudio PUBLIC MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_WASAPI)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(kinetik-miniaudio PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
