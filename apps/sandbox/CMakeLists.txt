add_executable(kinetik-sandbox main.cpp)
target_link_libraries(kinetik-sandbox PRIVATE kinetik-core)

if(BUILD_TESTING)
    add_test(NAME sandbox.startup COMMAND kinetik-sandbox)
    set_tests_properties(sandbox.startup PROPERTIES TIMEOUT 10)
endif()
