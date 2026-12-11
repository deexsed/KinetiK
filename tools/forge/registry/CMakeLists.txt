add_library(kinetik-forge-registry STATIC asset_registry.cpp)
target_include_directories(kinetik-forge-registry PUBLIC include)
target_link_libraries(kinetik-forge-registry PUBLIC kinetik-core PRIVATE nlohmann_json::nlohmann_json bcrypt)

add_executable(assetc main.cpp)
target_link_libraries(assetc PRIVATE kinetik-forge-registry)

if(BUILD_TESTING)
    add_executable(kinetik-asset-registry-tests ${PROJECT_SOURCE_DIR}/tests/assets/asset_registry.cpp)
    target_link_libraries(kinetik-asset-registry-tests PRIVATE kinetik-forge-registry)
    add_test(NAME forge.asset-registry COMMAND kinetik-asset-registry-tests)
endif()
