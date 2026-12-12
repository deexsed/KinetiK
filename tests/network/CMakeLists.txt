find_package(GameNetworkingSockets CONFIG REQUIRED)
if(NOT TARGET GameNetworkingSockets::GameNetworkingSockets_s)
    message(FATAL_ERROR "Install the static GameNetworkingSockets package, e.g. vcpkg x64-windows-static-md")
endif()
if(NOT TARGET kinetik-vehicle-prototype OR NOT TARGET kinetik-collision-format)
    message(FATAL_ERROR "The UDP prototype requires the vehicle and collision prototypes")
endif()

add_library(kinetik-network-wire STATIC wire.cpp)
target_link_libraries(kinetik-network-wire PUBLIC kinetik-collision-format)
target_include_directories(kinetik-network-wire PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(kinetik-network-spike main.cpp server.cpp client.cpp transport.cpp)
target_link_libraries(kinetik-network-spike PRIVATE
    kinetik-core
    kinetik-network-wire
    kinetik-vehicle-prototype
    kinetik-physics)
if(TARGET GameNetworkingSockets::static)
    target_link_libraries(kinetik-network-spike PRIVATE GameNetworkingSockets::static)
else()
    target_link_libraries(kinetik-network-spike PRIVATE GameNetworkingSockets::shared)
endif()
if(KINETIK_TRACY)
    target_link_libraries(kinetik-network-spike PRIVATE Tracy::TracyClient)
endif()

if(BUILD_TESTING)
    add_executable(kinetik-network-wire-tests wire_tests.cpp)
    target_link_libraries(kinetik-network-wire-tests PRIVATE kinetik-network-wire)
    add_test(NAME network.wire-format COMMAND kinetik-network-wire-tests)
    set_tests_properties(network.wire-format PROPERTIES TIMEOUT 5)
endif()
