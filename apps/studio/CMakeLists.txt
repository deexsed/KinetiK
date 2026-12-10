find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Quick QuickControls2 Test)

qt_add_executable(kinetik-studio-spike main.cpp viewport.cpp viewport.hpp)
target_link_libraries(kinetik-studio-spike PRIVATE kinetik-vulkan Qt6::Quick Qt6::QuickControls2 Qt6::Test)
set_target_properties(kinetik-studio-spike PROPERTIES AUTOMOC ON)
qt_add_resources(kinetik-studio-spike "studio-spike"
    PREFIX "/"
    FILES Main.qml)
if(KINETIK_TRACY)
    target_link_libraries(kinetik-studio-spike PRIVATE Tracy::TracyClient)
endif()
