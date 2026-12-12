add_executable(kinetik-collision-check collision_check.cpp)
target_link_libraries(kinetik-collision-check PRIVATE kinetik-collision-format kinetik-physics Jolt)

add_test(NAME collision.codec COMMAND kinetik-collision-check --self-test)
set_tests_properties(collision.codec PROPERTIES TIMEOUT 20)

if(TARGET kinetik-forge-collision)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/barrier.map.json")
    set(artifact "${CMAKE_CURRENT_BINARY_DIR}/barrier.kcol")
    add_test(NAME collision.source-roundtrip
        COMMAND kinetik-forge-collision roundtrip "${source}" "${CMAKE_CURRENT_BINARY_DIR}/barrier.roundtrip.json")
    add_test(NAME collision.windows-forge
        COMMAND kinetik-forge-collision compile "${source}" "${artifact}")
    set_tests_properties(collision.windows-forge PROPERTIES FIXTURES_SETUP collision-artifact)
    add_test(NAME collision.load-forge COMMAND kinetik-collision-check "${artifact}")
    set_tests_properties(collision.load-forge PROPERTIES FIXTURES_REQUIRED collision-artifact TIMEOUT 20)
endif()
