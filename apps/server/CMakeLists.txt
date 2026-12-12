add_executable(kinetik-game-server main.cpp)
target_link_libraries(kinetik-game-server PRIVATE kinetik-core kinetik-destruction-state kinetik-physics)

include(GNUInstallDirs)
install(TARGETS kinetik-game-server RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(BUILD_TESTING)
    add_test(NAME server.startup COMMAND kinetik-game-server)
    set_tests_properties(server.startup PROPERTIES TIMEOUT 10)
endif()
