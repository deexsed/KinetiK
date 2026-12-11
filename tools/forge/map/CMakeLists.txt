add_executable(kinetik-forge-map main.cpp map_collision.cpp)
target_link_libraries(kinetik-forge-map PRIVATE
    kinetik-collision-format kinetik-scene-format kinetik-map-package
    kinetik-forge-gltf kinetik-forge-registry)
