add_executable(kinetik-world-tests world_lifecycle.cpp)
target_link_libraries(kinetik-world-tests PRIVATE kinetik-world)

add_test(NAME world.lifecycle COMMAND kinetik-world-tests)
set_tests_properties(world.lifecycle PROPERTIES TIMEOUT 15)
