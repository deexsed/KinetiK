cmake_minimum_required(VERSION 3.25)

set(directory "${TEST_DIRECTORY}/Импорт карты 🛰")
set(source_name "Треугольник 試験.gltf")
set(source "${directory}/${source_name}")
set(mesh "${directory}/Результат 🛰.kmesh")
file(MAKE_DIRECTORY "${directory}")
file(READ "${SOURCE}" gltf)
string(REPLACE "\"version\": \"2.0\"" "\"version\": \"2.0\", \"generator\": \"Название 試験 🛰\"" gltf "${gltf}")
file(WRITE "${source}" "${gltf}")

get_filename_component(reference_root "${SOURCE}" DIRECTORY)
get_filename_component(reference_name "${SOURCE}" NAME)
execute_process(COMMAND "${FORGE}" "${reference_root}" "${reference_name}" "${TEST_DIRECTORY}/reference.kmesh"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${FORGE}" "${directory}" "${source_name}" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
file(READ "${mesh}" actual HEX)
set(absent_tangent "00000000000000000000000000000000")
string(CONCAT expected "4b4d534807000000030000000300000001000000"
    "52b81ebf295c0f3f00000000" "0000000000000000" "9a9919bf00000000cdcc4c3f" "${absent_tangent}"
    "52b81e3f295c0f3f00000000" "0000803f00000000" "9a99193f00000000cdcc4c3f" "${absent_tangent}"
    "0000000052b81ebf00000000" "0000003f0000803f" "00000000000000000000803f" "${absent_tangent}"
    "000000000100000002000000" "0000000003000000ffffffff0000000000000000")
if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Forge did not preserve the glTF positions, upper-left UVs, normals and absent tangents")
endif()

function(expect_rejection input message_fragment)
    file(WRITE "${source}" "${input}")
    execute_process(COMMAND "${FORGE}" "${directory}" "${source_name}" "${mesh}"
        RESULT_VARIABLE result ERROR_VARIABLE diagnosis)
    if(NOT result STREQUAL "1" OR NOT diagnosis MATCHES "${message_fragment}")
        message(FATAL_ERROR "Forge did not reject malformed glTF. Expected ${message_fragment}. Exit ${result}. ${diagnosis}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
        COMMAND_ERROR_IS_FATAL ANY)
endfunction()

string(ASCII 255 invalid_byte)
string(REPLACE "Название" "${invalid_byte}" invalid "${gltf}")
expect_rejection("${invalid}" "Expected UTF-8 glTF 2.0 JSON")
string(REPLACE "VEC2" "VEC4" invalid "${gltf}")
expect_rejection("${invalid}" "glTF accessor")
string(REPLACE "NORMAL" "_NORMAL" invalid "${gltf}")
expect_rejection("${invalid}" "expected POSITION, NORMAL")
string(REPLACE "\"byteOffset\": 36" "\"byteOffset\": 4294967295" invalid "${gltf}")
expect_rejection("${invalid}" "glTF buffer view")
string(REPLACE "FK4Hr8AAAAAAAAAAAAAAAAAAIA" "FK4Hr8AAAAAAACAfwAAAAAAAIA" invalid "${gltf}")
expect_rejection("${invalid}" "glTF.*finite|[Nn]on-finite")
string(REPLACE "mpkZvwAAAADNzEw/" "AAAAAAAAAAAAAAAA" invalid "${gltf}")
expect_rejection("${invalid}" "normal must have unit length")

# Point glTF buffer views at the independently verified vertex and index bytes.
file(MAKE_DIRECTORY "${directory}/Буферы")
file(COPY_FILE "${TEST_DIRECTORY}/reference.kmesh" "${directory}/Буферы/Вершины 🛰.bin")
set(external [=[
{
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1, "NORMAL": 2}, "indices": 3}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "type": "VEC3", "count": 3, "min": [-0.62, -0.62, 0], "max": [0.62, 0.56, 0]},
    {"bufferView": 0, "byteOffset": 12, "componentType": 5126, "type": "VEC2", "count": 3},
    {"bufferView": 0, "byteOffset": 20, "componentType": 5126, "type": "VEC3", "count": 3},
    {"bufferView": 1, "componentType": 5125, "type": "SCALAR", "count": 3}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 20, "byteLength": 144, "byteStride": 48, "target": 34962},
    {"buffer": 0, "byteOffset": 164, "byteLength": 12, "target": 34963}
  ],
  "buffers": [{"byteLength": 196, "uri": "Буферы/Вершины%20🛰.bin"}]
}
]=])
file(WRITE "${source}" "${external}")
execute_process(COMMAND "${FORGE}" "${directory}" "${source_name}" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${TEST_DIRECTORY}/reference.kmesh" "${mesh}"
    COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "Буферы/" "../Буферы/" invalid "${external}")
expect_rejection("${invalid}" "must stay inside the source root")
