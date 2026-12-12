add_executable(kinetik-scene-tests scene_serialization.cpp)
target_link_libraries(kinetik-scene-tests PRIVATE kinetik-scene-format)

add_test(NAME scene.serialization COMMAND kinetik-scene-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
set_tests_properties(scene.serialization PROPERTIES TIMEOUT 20)

add_executable(kinetik-project-tests project.cpp)
target_link_libraries(kinetik-project-tests PRIVATE kinetik-scene-format)
if(WIN32)
    set(project_test_root "${PROJECT_SOURCE_DIR}/temp/project")
else()
    # The Linux toolchain also runs against a read-only source mount.
    set(project_test_root "${CMAKE_CURRENT_BINARY_DIR}/temp/project")
endif()
add_test(NAME scene.project COMMAND kinetik-project-tests "${project_test_root}")
set_tests_properties(scene.project PROPERTIES TIMEOUT 20)

add_executable(kinetik-map-package-tests map_package_check.cpp)
target_link_libraries(kinetik-map-package-tests PRIVATE kinetik-map-package)

add_test(NAME scene.map-package COMMAND kinetik-map-package-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
set_tests_properties(scene.map-package PROPERTIES TIMEOUT 20)

add_executable(kinetik-map-world-tests map_world.cpp)
target_link_libraries(kinetik-map-world-tests PRIVATE kinetik-map-package)
add_test(NAME scene.map-world COMMAND kinetik-map-world-tests)
set_tests_properties(scene.map-world PROPERTIES TIMEOUT 20)

add_executable(kinetik-destruction-state-tests destruction_state.cpp)
target_link_libraries(kinetik-destruction-state-tests PRIVATE kinetik-destruction-state)
add_test(NAME scene.destruction-state COMMAND kinetik-destruction-state-tests)
set_tests_properties(scene.destruction-state PROPERTIES TIMEOUT 20)
