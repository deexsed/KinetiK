add_executable(kinetik-physics-step physics_step.cpp)
target_link_libraries(kinetik-physics-step PRIVATE kinetik-core kinetik-physics Jolt)
if(KINETIK_TRACY)
    target_link_libraries(kinetik-physics-step PRIVATE Tracy::TracyClient)
endif()

add_test(NAME physics.fixed-step COMMAND kinetik-physics-step)
set_tests_properties(physics.fixed-step PROPERTIES TIMEOUT 20)
