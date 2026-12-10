include(FetchContent)

FetchContent_Declare(entt
    URL https://codeload.github.com/skypjack/entt/tar.gz/b4e58bdd364ad72246c123a0c28538eab3252672 # v3.16.0
    URL_HASH SHA256=3e996cf255b09527faf995c7c36e3daf92cefa0fb37540a4b9c359af557e19cd
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(entt)

add_library(kinetik-world STATIC world.cpp)
target_include_directories(kinetik-world PUBLIC include)
target_link_libraries(kinetik-world PUBLIC kinetik-core PRIVATE EnTT::EnTT)
