add_library(kinetik-game-modes STATIC team_deathmatch.cpp effects.cpp)
target_include_directories(kinetik-game-modes PUBLIC include)
target_link_libraries(kinetik-game-modes PUBLIC kinetik-core)

if(BUILD_TESTING)
    add_executable(kinetik-match-tests team_deathmatch_tests.cpp)
    target_link_libraries(kinetik-match-tests PRIVATE kinetik-game-modes)
    add_test(NAME game.team-deathmatch COMMAND kinetik-match-tests)
endif()
