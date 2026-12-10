cmake_minimum_required(VERSION 3.25)

set(server_stage "${BUNDLE_DIRECTORY}/server")
set(client_stage "${BUNDLE_DIRECTORY}/client")
file(MAKE_DIRECTORY "${server_stage}" "${client_stage}")

execute_process(
    COMMAND "${FORGE}" compile "${MAP_SOURCE}" "${server_stage}/barrier.kcol"
    OUTPUT_VARIABLE forge_output
    COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCH "revision=([0-9a-f]+)" revision_line "${forge_output}")
set(revision "${CMAKE_MATCH_1}")
string(LENGTH "${revision}" revision_size)
if(NOT revision_size EQUAL 64)
    message(FATAL_ERROR "Forge did not produce a valid gameplay content revision: ${forge_output}")
endif()

file(COPY "${server_stage}/barrier.kcol" DESTINATION "${client_stage}")
set(client_only triangle.kmesh triangle-albedo.ktx2 triangle-albedo.vs.spv triangle-albedo.ps.spv)
foreach(resource IN LISTS client_only)
    file(COPY "${CLIENT_RESOURCES}/${resource}" DESTINATION "${client_stage}")
endforeach()

foreach(target IN ITEMS windows-client linux-server)
    set(files manifest.txt barrier.kcol)
    if(target STREQUAL "windows-client")
        set(staging "${client_stage}")
        list(APPEND files ${client_only})
    else()
        set(staging "${server_stage}")
    endif()
    file(WRITE "${staging}/manifest.txt" "target=${target}\nrevision=${revision}\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar cf "${BUNDLE_DIRECTORY}/${target}.zip.tmp" --format=zip -- ${files}
        WORKING_DIRECTORY "${staging}"
        COMMAND_ERROR_IS_FATAL ANY)
    file(RENAME "${BUNDLE_DIRECTORY}/${target}.zip.tmp" "${BUNDLE_DIRECTORY}/${target}.zip")
endforeach()
