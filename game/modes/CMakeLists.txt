add_library(kinetik-game-modes STATIC team_deathmatch.cpp effects.cpp lineup.cpp admission.cpp)
target_include_directories(kinetik-game-modes PUBLIC include PRIVATE "${PROJECT_SOURCE_DIR}/contracts")
target_link_libraries(kinetik-game-modes PUBLIC kinetik-core kinetik-map-package kinetik-vehicle-control
    PRIVATE nlohmann_json::nlohmann_json)

if(BUILD_TESTING)
    add_executable(kinetik-lineup-tests lineup_tests.cpp)
    target_link_libraries(kinetik-lineup-tests PRIVATE kinetik-game-modes)
    add_test(NAME game.lineup COMMAND kinetik-lineup-tests "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
    add_executable(kinetik-match-tests team_deathmatch_tests.cpp)
    target_link_libraries(kinetik-match-tests PRIVATE kinetik-game-modes)
    add_test(NAME game.team-deathmatch COMMAND kinetik-match-tests)
endif()
