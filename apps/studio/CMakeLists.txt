find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Quick QuickControls2 Test)

add_library(kinetik-studio-document STATIC scene_document.cpp)
target_include_directories(kinetik-studio-document PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kinetik-studio-document PUBLIC kinetik-scene-format)

qt_add_executable(kinetik-studio-spike main.cpp studio_document.cpp studio_document.hpp
    viewport.cpp viewport.hpp workspace_settings.cpp workspace_settings.hpp)
target_link_libraries(kinetik-studio-spike PRIVATE
    kinetik-studio-document kinetik-rendering-camera kinetik-vulkan Qt6::Quick Qt6::QuickControls2 Qt6::Test)
set_target_properties(kinetik-studio-spike PROPERTIES AUTOMOC ON)

set(studio_logo "${PROJECT_SOURCE_DIR}/assets/branding/studio-dark.svg")
set(studio_icon "${PROJECT_SOURCE_DIR}/assets/branding/studio-app.png")
set_source_files_properties("${studio_logo}" PROPERTIES QT_RESOURCE_ALIAS "studio/branding/studio-dark.svg")
set_source_files_properties("${studio_icon}" PROPERTIES QT_RESOURCE_ALIAS "studio/branding/studio-app.png")
foreach(name IN ITEMS entity grid snap translate rotate scale)
    set(icon "${PROJECT_SOURCE_DIR}/assets/studio/icons/${name}.svg")
    set_source_files_properties("${icon}" PROPERTIES QT_RESOURCE_ALIAS "studio/icons/${name}.svg")
    list(APPEND studio_icons "${icon}")
endforeach()
qt_add_resources(kinetik-studio-spike "studio-spike"
    PREFIX "/"
    FILES Main.qml "${studio_logo}" "${studio_icon}" ${studio_icons})

if(BUILD_TESTING)
    add_executable(kinetik-scene-document-check "${PROJECT_SOURCE_DIR}/tests/studio/scene_document.cpp")
    target_link_libraries(kinetik-scene-document-check PRIVATE kinetik-studio-document)
    add_test(NAME studio.scene-document COMMAND kinetik-scene-document-check)

    add_executable(kinetik-translate-gizmo-check "${PROJECT_SOURCE_DIR}/tests/studio/translate_gizmo.cpp")
    target_include_directories(kinetik-translate-gizmo-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-translate-gizmo-check PRIVATE kinetik-rendering-camera)
    add_test(NAME studio.translate-gizmo COMMAND kinetik-translate-gizmo-check)

    add_executable(kinetik-rotate-gizmo-check "${PROJECT_SOURCE_DIR}/tests/studio/rotate_gizmo.cpp")
    target_include_directories(kinetik-rotate-gizmo-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-rotate-gizmo-check PRIVATE kinetik-rendering-camera)
    add_test(NAME studio.rotate-gizmo COMMAND kinetik-rotate-gizmo-check)

    qt_add_executable(kinetik-studio-document-check
        "${PROJECT_SOURCE_DIR}/tests/studio/studio_document.cpp" studio_document.cpp studio_document.hpp)
    set_target_properties(kinetik-studio-document-check PROPERTIES AUTOMOC ON)
    target_link_libraries(kinetik-studio-document-check PRIVATE kinetik-studio-document Qt6::Gui Qt6::Test)
    add_test(NAME studio.document-model COMMAND kinetik-studio-document-check)

    add_executable(kinetik-workspace-check "${PROJECT_SOURCE_DIR}/tests/studio/workspace_settings.cpp" workspace_settings.cpp)
    target_include_directories(kinetik-workspace-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-workspace-check PRIVATE Qt6::Core)
    add_test(NAME studio.workspace-settings COMMAND kinetik-workspace-check)
endif()
if(KINETIK_TRACY)
    target_link_libraries(kinetik-studio-spike PRIVATE Tracy::TracyClient)
endif()
