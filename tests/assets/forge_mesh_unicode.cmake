cmake_minimum_required(VERSION 3.25)

set(directory "${TEST_DIRECTORY}/Импорт карты 🛰")
set(source "${directory}/Треугольник 試験.gltf")
set(mesh "${directory}/Результат 🛰.kmesh")
file(MAKE_DIRECTORY "${directory}")
file(READ "${SOURCE}" gltf)
string(REPLACE "\"version\": \"2.0\"" "\"version\": \"2.0\", \"generator\": \"Название 試験 🛰\"" gltf "${gltf}")
file(WRITE "${source}" "${gltf}")

execute_process(COMMAND "${FORGE}" "${SOURCE}" "${TEST_DIRECTORY}/reference.kmesh"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${FORGE}" "${source}" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)

string(ASCII 255 invalid_byte)
string(REPLACE "Название" "${invalid_byte}" gltf "${gltf}")
file(WRITE "${source}" "${gltf}")
execute_process(COMMAND "${FORGE}" "${source}" "${mesh}"
    RESULT_VARIABLE result ERROR_VARIABLE diagnosis)
if(NOT result STREQUAL "1" OR NOT diagnosis MATCHES "Invalid UTF-8 JSON")
    message(FATAL_ERROR "Forge did not reject malformed UTF-8. Exit ${result}. ${diagnosis}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
