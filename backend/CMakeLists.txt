find_package(OpenSSL 3 REQUIRED COMPONENTS SSL)
pkg_check_modules(KINETIK_HTTP REQUIRED IMPORTED_TARGET cpp-httplib=0.18.7)
pkg_check_modules(KINETIK_PQ REQUIRED IMPORTED_TARGET libpq=17.12)
add_library(kinetik-db STATIC db.cpp)
target_include_directories(kinetik-db PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kinetik-db PUBLIC PkgConfig::KINETIK_PQ)
include(${PROJECT_SOURCE_DIR}/cmake/StrictJson.cmake)
add_subdirectory(accounts)
add_subdirectory(../apps/account "${CMAKE_CURRENT_BINARY_DIR}/account")
add_executable(kinetik-game-backend main.cpp results/store.cpp public_api.cpp)
target_include_directories(kinetik-game-backend PRIVATE "${PROJECT_SOURCE_DIR}/contracts"
    "${PROJECT_SOURCE_DIR}/engine/core/include")
target_link_libraries(kinetik-game-backend PRIVATE kinetik-result-contract
    PkgConfig::KINETIK_HTTP kinetik-db kinetik-accounts kinetik-strict-json OpenSSL::SSL)
install(TARGETS kinetik-game-backend RUNTIME DESTINATION bin)
install(FILES results/001_match_results.sql economy/002_accounts.sql economy/003_rewards.sql
    economy/004_store.sql economy/006_matches.sql economy/007_matchmaking.sql economy/grants.sql
    DESTINATION share/kinetik/migrations)
