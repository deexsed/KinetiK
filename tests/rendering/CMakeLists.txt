add_executable(kinetik-quality-tests quality.cpp)
target_link_libraries(kinetik-quality-tests PRIVATE kinetik-rendering-camera kinetik-world)
add_test(NAME rendering.quality COMMAND kinetik-quality-tests)

add_executable(kinetik-camera-tests camera_projection.cpp)
target_link_libraries(kinetik-camera-tests PRIVATE kinetik-rendering-camera)

add_test(NAME rendering.camera-projection COMMAND kinetik-camera-tests)
set_tests_properties(rendering.camera-projection PROPERTIES TIMEOUT 15)

add_executable(kinetik-editor-camera-tests editor_camera.cpp)
target_link_libraries(kinetik-editor-camera-tests PRIVATE kinetik-rendering-camera)

add_test(NAME rendering.editor-camera COMMAND kinetik-editor-camera-tests)
set_tests_properties(rendering.editor-camera PROPERTIES TIMEOUT 15)

add_executable(kinetik-debug-draw-tests debug_draw.cpp)
target_link_libraries(kinetik-debug-draw-tests PRIVATE kinetik-rendering-debug-draw)

add_test(NAME rendering.debug-draw COMMAND kinetik-debug-draw-tests)
set_tests_properties(rendering.debug-draw PROPERTIES TIMEOUT 15)

add_executable(kinetik-debris-tests cosmetic_debris.cpp)
target_link_libraries(kinetik-debris-tests PRIVATE kinetik-rendering-debug-draw kinetik-world kinetik-collision-format)
add_test(NAME rendering.cosmetic-debris COMMAND kinetik-debris-tests)
set_tests_properties(rendering.cosmetic-debris PROPERTIES TIMEOUT 15)

add_executable(kinetik-effects-tests effects.cpp)
target_link_libraries(kinetik-effects-tests PRIVATE kinetik-rendering-debug-draw kinetik-world kinetik-collision-format)
add_test(NAME rendering.effects COMMAND kinetik-effects-tests)
set_tests_properties(rendering.effects PROPERTIES TIMEOUT 15)

add_executable(kinetik-surface-material-tests surface_material.cpp)
target_link_libraries(kinetik-surface-material-tests PRIVATE kinetik-rendering-surface-material)
add_test(NAME rendering.surface-material COMMAND kinetik-surface-material-tests)
set_tests_properties(rendering.surface-material PROPERTIES TIMEOUT 15)
