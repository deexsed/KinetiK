add_library(kinetik-rendering-camera INTERFACE)
target_include_directories(kinetik-rendering-camera INTERFACE include)
target_compile_features(kinetik-rendering-camera INTERFACE cxx_std_23)

add_library(kinetik-rendering-debug-draw INTERFACE)
target_include_directories(kinetik-rendering-debug-draw INTERFACE include)
target_compile_features(kinetik-rendering-debug-draw INTERFACE cxx_std_23)

add_library(kinetik-rendering-surface-material INTERFACE)
target_include_directories(kinetik-rendering-surface-material INTERFACE include)
target_link_libraries(kinetik-rendering-surface-material INTERFACE kinetik-world kinetik-mesh-format)
