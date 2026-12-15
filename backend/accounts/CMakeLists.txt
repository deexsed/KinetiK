pkg_check_modules(KINETIK_ICU REQUIRED IMPORTED_TARGET icu-uc=76.1)
add_library(kinetik-account-policy STATIC nickname.cpp)
target_link_libraries(kinetik-account-policy PRIVATE PkgConfig::KINETIK_ICU)
target_include_directories(kinetik-account-policy PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(kinetik-accounts STATIC auth.cpp)
target_link_libraries(kinetik-accounts PUBLIC kinetik-db kinetik-account-policy PRIVATE OpenSSL::Crypto)
install(FILES 005_auth.sql DESTINATION share/kinetik/migrations)

if(BUILD_TESTING)
    add_executable(kinetik-account-tests auth_tests.cpp)
    target_link_libraries(kinetik-account-tests PRIVATE kinetik-accounts)
    add_test(NAME backend.accounts COMMAND kinetik-account-tests)
endif()
