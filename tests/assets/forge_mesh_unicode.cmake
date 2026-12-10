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
file(READ "${mesh}" actual HEX)
string(CONCAT expected "4b4d534804000000" "52b81ebf295c0f3f0000000052b81e3f295c0f3f000000000000000052b81ebf00000000"
    "00000000000000000000803f000000000000003f0000803f"
    "9a9919bf00000000cdcc4c3f9a99193f00000000cdcc4c3f00000000000000000000803f")
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Forge did not preserve the glTF positions, upper-left texture coordinates and normals")
endif()

function(expect_rejection input message_fragment)
    file(WRITE "${source}" "${input}")
    execute_process(COMMAND "${FORGE}" "${source}" "${mesh}"
        RESULT_VARIABLE result ERROR_VARIABLE diagnosis)
    if(NOT result STREQUAL "1" OR NOT diagnosis MATCHES "${message_fragment}")
        message(FATAL_ERROR "Forge did not reject malformed glTF. Expected ${message_fragment}. Exit ${result}. ${diagnosis}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
        COMMAND_ERROR_IS_FATAL ANY)
endfunction()

string(ASCII 255 invalid_byte)
string(REPLACE "Название" "${invalid_byte}" invalid "${gltf}")
expect_rejection("${invalid}" "Invalid UTF-8 JSON")
string(REPLACE "TEXCOORD_0" "TEXCOORD_1" invalid "${gltf}")
expect_rejection("${invalid}" "FLOAT VEC2 TEXCOORD_0")
string(REPLACE "NORMAL" "_NORMAL" invalid "${gltf}")
expect_rejection("${invalid}" "FLOAT VEC3 NORMAL")
string(REPLACE "\"byteOffset\": 36" "\"byteOffset\": 32" invalid "${gltf}")
expect_rejection("${invalid}" "three contiguous views")
string(REPLACE "FK4Hr8AAAAAAAAAAAAAAAAAAIA" "FK4Hr8AAAAAAACAfwAAAAAAAIA" invalid "${gltf}")
expect_rejection("${invalid}" "Non-finite triangle coordinate")
string(REPLACE "mpkZvwAAAADNzEw/" "AAAAAAAAAAAAAAAA" invalid "${gltf}")
expect_rejection("${invalid}" "Triangle normal must have unit length")
