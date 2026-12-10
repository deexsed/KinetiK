add_executable(kinetik-camera-tests camera_projection.cpp)
target_link_libraries(kinetik-camera-tests PRIVATE kinetik-rendering-camera)

add_test(NAME rendering.camera-projection COMMAND kinetik-camera-tests)
set_tests_properties(rendering.camera-projection PROPERTIES TIMEOUT 15)
