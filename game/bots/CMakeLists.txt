add_library(kinetik-bot-driver STATIC driver.cpp)
target_link_libraries(kinetik-bot-driver PUBLIC kinetik-replication PRIVATE kinetik-game-modes)

add_executable(kinetik-bot main.cpp)
target_link_libraries(kinetik-bot PRIVATE kinetik-bot-driver kinetik-network-client kinetik-kpak)

if(BUILD_TESTING)
    add_executable(kinetik-bot-tests driver_tests.cpp)
    target_link_libraries(kinetik-bot-tests PRIVATE kinetik-bot-driver)
    add_test(NAME game.bot COMMAND kinetik-bot-tests)
endif()
