set(bundle_directory "${PROJECT_BINARY_DIR}/phase1-bundles")
set(map_source "${PROJECT_SOURCE_DIR}/tests/collision/barrier.map.json")
set(resource_directory "${KINETIK_CLIENT_SPIKE_RESOURCES}")
set(bundle_script "${CMAKE_CURRENT_SOURCE_DIR}/package.cmake")
set(client_assets triangle.kmesh triangle-albedo.ktx2 triangle-near.kmat triangle-far.kmat
    triangle-lit.vs.spv triangle-lit.ps.spv triangle-solid.vs.spv triangle-solid.ps.spv
    debug-line.vs.spv debug-line.ps.spv tonemap.vs.spv tonemap.ps.spv shadow.vs.spv
    shadow-mask.vs.spv shadow-mask.ps.spv)
list(TRANSFORM client_assets PREPEND "${resource_directory}/" OUTPUT_VARIABLE client_inputs)

add_custom_command(
    OUTPUT "${bundle_directory}/windows-client.zip" "${bundle_directory}/linux-server.zip"
    COMMAND "${CMAKE_COMMAND}"
        "-DFORGE=$<TARGET_FILE:kinetik-forge-collision>"
        "-DFORGE_MATERIAL=$<TARGET_FILE:kinetik-forge-material>"
        "-DMAP_SOURCE=${map_source}"
        "-DCLIENT_RESOURCES=${resource_directory}"
        "-DCLIENT_ASSETS=${client_assets}"
        "-DBUNDLE_DIRECTORY=${bundle_directory}"
        -P "${bundle_script}"
    DEPENDS kinetik-forge-collision kinetik-forge-material "${map_source}" "${bundle_script}" ${client_inputs}
    VERBATIM)
add_custom_target(kinetik-phase1-bundles
    DEPENDS "${bundle_directory}/windows-client.zip" "${bundle_directory}/linux-server.zip")
add_dependencies(kinetik-phase1-bundles kinetik-triangle-mesh kinetik-triangle-albedo
    kinetik-triangle-materials kinetik-triangle-shaders)
