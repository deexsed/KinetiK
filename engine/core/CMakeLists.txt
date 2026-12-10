add_library(kinetik-core STATIC src/file.cpp src/log.cpp src/uuid.cpp src/version.cpp)
target_include_directories(kinetik-core PUBLIC include)
target_compile_features(kinetik-core PUBLIC cxx_std_23)
target_compile_definitions(kinetik-core PRIVATE KINETIK_VERSION="${PROJECT_VERSION}")
