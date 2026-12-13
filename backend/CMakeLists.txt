find_package(OpenSSL 3 REQUIRED COMPONENTS SSL)
pkg_check_modules(KINETIK_HTTP REQUIRED IMPORTED_TARGET cpp-httplib=0.18.7)
pkg_check_modules(KINETIK_PQ REQUIRED IMPORTED_TARGET libpq=17.12)
add_executable(kinetik-game-backend main.cpp results/store.cpp)
target_link_libraries(kinetik-game-backend PRIVATE kinetik-result-contract
    PkgConfig::KINETIK_HTTP PkgConfig::KINETIK_PQ OpenSSL::SSL)
install(TARGETS kinetik-game-backend RUNTIME DESTINATION bin)
install(FILES results/001_match_results.sql DESTINATION share/kinetik/migrations)
