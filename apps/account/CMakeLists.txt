find_package(CURL 8.14.1 EXACT REQUIRED)
add_executable(kinetik-account-client main.cpp)
target_link_libraries(kinetik-account-client PRIVATE CURL::libcurl kinetik-strict-json)
install(TARGETS kinetik-account-client RUNTIME DESTINATION bin)
