add_executable(kinetik-world-tests world_lifecycle.cpp)
target_link_libraries(kinetik-world-tests PRIVATE kinetik-world)

add_test(NAME world.lifecycle COMMAND kinetik-world-tests)
set_tests_properties(world.lifecycle PROPERTIES TIMEOUT 15)

add_executable(kinetik-world-transform-tests world_transform.cpp)
target_link_libraries(kinetik-world-transform-tests PRIVATE kinetik-world)

add_test(NAME world.transform COMMAND kinetik-world-transform-tests)
set_tests_properties(world.transform PROPERTIES TIMEOUT 15)
