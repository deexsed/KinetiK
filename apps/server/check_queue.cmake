# Relay the server's loopback address through both client processes.
execute_process(
    COMMAND "${PROBE}" server
    COMMAND "${PROBE}" slow
    COMMAND "${PROBE}" healthy
    RESULTS_VARIABLE statuses TIMEOUT 12)
if(NOT statuses STREQUAL "0;0;0")
    message(FATAL_ERROR "Reliable queue probe failed (${statuses})")
endif()
