add_executable(kinetik-scene-tests scene_serialization.cpp)
target_link_libraries(kinetik-scene-tests PRIVATE kinetik-scene-format)

add_test(NAME scene.serialization COMMAND kinetik-scene-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
set_tests_properties(scene.serialization PROPERTIES TIMEOUT 20)

add_executable(kinetik-map-package-tests map_package_check.cpp)
target_link_libraries(kinetik-map-package-tests PRIVATE kinetik-map-package)

add_test(NAME scene.map-package COMMAND kinetik-map-package-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
set_tests_properties(scene.map-package PROPERTIES TIMEOUT 20)
