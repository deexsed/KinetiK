find_package(Qt6 6.12.1 EXACT REQUIRED COMPONENTS Quick QuickControls2 Test)

add_library(kinetik-studio-document STATIC scene_document.cpp)
target_include_directories(kinetik-studio-document PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kinetik-studio-document PUBLIC kinetik-scene-format)

add_library(kinetik-studio-assets STATIC asset_browser.cpp asset_browser.hpp)
set_target_properties(kinetik-studio-assets PROPERTIES AUTOMOC ON)
target_include_directories(kinetik-studio-assets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(kinetik-studio-assets PUBLIC Qt6::Core Qt6::Gui kinetik-core kinetik-scene-format
    PRIVATE kinetik-forge-registry kinetik-forge-gltf kinetik-forge-texture)

add_library(kinetik-studio-model STATIC studio_document.cpp studio_document.hpp lineup_document.cpp lineup_document.hpp)
set_target_properties(kinetik-studio-model PROPERTIES AUTOMOC ON)
target_link_libraries(kinetik-studio-model PUBLIC kinetik-studio-document Qt6::Gui
    PRIVATE kinetik-physics kinetik-game-modes kinetik-replication)

qt_add_executable(kinetik-studio-spike main.cpp
    viewport.cpp viewport.hpp thumbnail_renderer.cpp thumbnail_renderer.hpp workspace_settings.cpp workspace_settings.hpp)
target_link_libraries(kinetik-studio-spike PRIVATE
    kinetik-studio-assets kinetik-studio-model kinetik-physics kinetik-box-geometry kinetik-forge-texture kinetik-rendering-camera
    kinetik-vulkan Qt6::Quick Qt6::QuickControls2 Qt6::Test)
set_target_properties(kinetik-studio-spike PROPERTIES AUTOMOC ON)

set_source_files_properties(StudioTheme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(kinetik-studio-spike
    URI KinetiK.Studio
    RESOURCE_PREFIX /qt/qml
    QML_FILES StudioTheme.qml)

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
    FILES Main.qml StudioWindow.qml PlayControls.qml EditorButton.qml InspectorField.qml NumericField.qml RigidBodyInspector.qml
          SegmentInspector.qml MaterialInspector.qml LightingInspector.qml ProjectMenu.qml LineupEditor.qml
          "${studio_logo}" "${studio_icon}" ${studio_icons})

if(BUILD_TESTING)
    add_executable(kinetik-render-alpha-check "${PROJECT_SOURCE_DIR}/tests/rendering/alpha_check.cpp"
        thumbnail_renderer.cpp)
    target_include_directories(kinetik-render-alpha-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-render-alpha-check PRIVATE kinetik-vulkan kinetik-forge-texture
        kinetik-rendering-camera Qt6::Gui)

    add_executable(kinetik-asset-browser-check "${PROJECT_SOURCE_DIR}/tests/studio/asset_browser.cpp")
    target_link_libraries(kinetik-asset-browser-check PRIVATE kinetik-studio-assets Qt6::Test)
    string(SHA256 assets_workspace "${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME studio.asset-browser COMMAND kinetik-asset-browser-check
        "${PROJECT_SOURCE_DIR}/tests/assets/triangle.gltf"
        "${PROJECT_SOURCE_DIR}/temp/studio-assets/${assets_workspace}")

    add_executable(kinetik-scene-document-check "${PROJECT_SOURCE_DIR}/tests/studio/scene_document.cpp")
    target_link_libraries(kinetik-scene-document-check PRIVATE kinetik-studio-document)
    add_test(NAME studio.scene-document COMMAND kinetik-scene-document-check)

    add_executable(kinetik-translate-gizmo-check "${PROJECT_SOURCE_DIR}/tests/studio/translate_gizmo.cpp")
    target_include_directories(kinetik-translate-gizmo-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-translate-gizmo-check PRIVATE kinetik-rendering-camera)
    add_test(NAME studio.translate-gizmo COMMAND kinetik-translate-gizmo-check)

    add_executable(kinetik-rotate-gizmo-check "${PROJECT_SOURCE_DIR}/tests/studio/rotate_gizmo.cpp")
    target_include_directories(kinetik-rotate-gizmo-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-rotate-gizmo-check PRIVATE kinetik-rendering-camera kinetik-mesh-format kinetik-core)
    add_test(NAME studio.rotate-gizmo COMMAND kinetik-rotate-gizmo-check)

    qt_add_executable(kinetik-studio-document-check "${PROJECT_SOURCE_DIR}/tests/studio/studio_document.cpp")
    target_link_libraries(kinetik-studio-document-check PRIVATE kinetik-studio-model Qt6::Test)
    add_test(NAME studio.document-model COMMAND kinetik-studio-document-check)

    add_executable(kinetik-lineup-check "${PROJECT_SOURCE_DIR}/tests/studio/lineup.cpp")
    target_link_libraries(kinetik-lineup-check PRIVATE kinetik-studio-model Qt6::Quick Qt6::QuickControls2 Qt6::Test)
    add_test(NAME studio.lineup COMMAND kinetik-lineup-check "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/temp/studio-lineup")
    set_tests_properties(studio.lineup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FORCE_STDERR_LOGGING=1;QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")

    add_executable(kinetik-garden-check "${PROJECT_SOURCE_DIR}/tests/studio/garden.cpp")
    target_link_libraries(kinetik-garden-check PRIVATE kinetik-studio-model kinetik-forge-registry)
    add_test(NAME studio.garden COMMAND kinetik-garden-check
        "${PROJECT_SOURCE_DIR}/assets/btr/map/steel-carnival-1889/assets"
        "${PROJECT_SOURCE_DIR}/temp/phase10")

    add_executable(kinetik-workspace-check "${PROJECT_SOURCE_DIR}/tests/studio/workspace_settings.cpp" workspace_settings.cpp)
    target_include_directories(kinetik-workspace-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(kinetik-workspace-check PRIVATE Qt6::Core)
    add_test(NAME studio.workspace-settings COMMAND kinetik-workspace-check)
endif()
if(KINETIK_TRACY)
    target_link_libraries(kinetik-studio-spike PRIVATE Tracy::TracyClient)
endif()
