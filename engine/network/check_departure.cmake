# Each process owns a GNS runtime. Pipe the bound loopback address to the client.
foreach(mode IN ITEMS reject accept)
    execute_process(
        COMMAND "${PROBE}" server "${mode}"
        COMMAND "${PROBE}" client "${mode}"
        RESULTS_VARIABLE statuses TIMEOUT 10)
    if(NOT statuses STREQUAL "0;0")
        message(FATAL_ERROR "Departure probe ${mode} failed (${statuses})")
    endif()
endforeach()
