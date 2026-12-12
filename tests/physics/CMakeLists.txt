add_executable(kinetik-physics-step physics_step.cpp)
target_link_libraries(kinetik-physics-step PRIVATE kinetik-core kinetik-physics Jolt)
if(KINETIK_TRACY)
    target_link_libraries(kinetik-physics-step PRIVATE Tracy::TracyClient)
endif()

add_test(NAME physics.fixed-step COMMAND kinetik-physics-step)
set_tests_properties(physics.fixed-step PROPERTIES TIMEOUT 20)

add_executable(kinetik-simulation-tests simulation_world.cpp)
target_link_libraries(kinetik-simulation-tests PRIVATE kinetik-physics)
add_test(NAME physics.simulation COMMAND kinetik-simulation-tests)
set_tests_properties(physics.simulation PROPERTIES TIMEOUT 20)

add_executable(kinetik-destruction-tests destruction.cpp)
target_link_libraries(kinetik-destruction-tests PRIVATE kinetik-physics kinetik-destruction-state)
add_test(NAME physics.destruction COMMAND kinetik-destruction-tests)
set_tests_properties(physics.destruction PROPERTIES TIMEOUT 20)

add_executable(kinetik-package-destruction-check package_destruction.cpp)
target_link_libraries(kinetik-package-destruction-check PRIVATE kinetik-physics kinetik-destruction-state)
