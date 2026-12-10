add_executable(kinetik-forge-collision main.cpp)
target_link_libraries(kinetik-forge-collision PRIVATE kinetik-collision-format nlohmann_json::nlohmann_json)
