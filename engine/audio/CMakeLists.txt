include("${PROJECT_SOURCE_DIR}/cmake/KinetikAudio.cmake")

add_library(kinetik-audio STATIC src/mixer.cpp)
target_include_directories(kinetik-audio PUBLIC include)
target_compile_features(kinetik-audio PUBLIC cxx_std_23)
target_link_libraries(kinetik-audio PRIVATE kinetik-miniaudio)
