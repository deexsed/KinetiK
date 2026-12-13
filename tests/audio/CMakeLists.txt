add_executable(kinetik-audio-tests mixer.cpp)
target_link_libraries(kinetik-audio-tests PRIVATE kinetik-audio)
add_test(NAME audio.mixer COMMAND kinetik-audio-tests "${PROJECT_SOURCE_DIR}/temp/phase10/audio")
set_tests_properties(audio.mixer PROPERTIES TIMEOUT 20)
