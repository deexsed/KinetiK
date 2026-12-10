add_executable(kinetik-forge-material main.cpp)
target_link_libraries(kinetik-forge-material PRIVATE
    kinetik-core kinetik-visual-material nlohmann_json::nlohmann_json)

set(materials)
set(albedo "${KINETIK_CLIENT_SPIKE_RESOURCES}/triangle-albedo.ktx2")
foreach(instance IN ITEMS near far)
    set(source "${PROJECT_SOURCE_DIR}/tests/assets/triangle-${instance}.material.json")
    set(output "${KINETIK_CLIENT_SPIKE_RESOURCES}/triangle-${instance}.kmat")
    add_custom_command(
        OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}"
        COMMAND kinetik-forge-material "${source}" "${output}.tmp"
        COMMAND "${CMAKE_COMMAND}" -E rename "${output}.tmp" "${output}"
        DEPENDS kinetik-forge-material "${source}" "${albedo}"
        VERBATIM)
    list(APPEND materials "${output}")
endforeach()
add_custom_target(kinetik-triangle-materials DEPENDS ${materials})
add_dependencies(kinetik-triangle-materials kinetik-triangle-albedo)

if(BUILD_TESTING)
    add_executable(kinetik-visual-material-check "${PROJECT_SOURCE_DIR}/tests/assets/visual_material_check.cpp")
    target_link_libraries(kinetik-visual-material-check PRIVATE kinetik-visual-material)
    add_dependencies(kinetik-visual-material-check kinetik-triangle-materials)
    add_test(NAME assets.visual-material
        COMMAND kinetik-visual-material-check ${materials} "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME assets.forge-material-unicode
        COMMAND "${CMAKE_COMMAND}" "-DFORGE=$<TARGET_FILE:kinetik-forge-material>"
        "-DCHECK=$<TARGET_FILE:kinetik-visual-material-check>"
        "-DALBEDO=${albedo}"
        "-DTEST_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/unicode"
        -P "${PROJECT_SOURCE_DIR}/tests/assets/forge_material_unicode.cmake")
endif()
