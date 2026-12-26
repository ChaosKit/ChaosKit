# ui_core intentionally uses Qt RHI and ShaderTools private headers.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(
  Qt6 6.8 REQUIRED
  COMPONENTS Core
             Gui
             GuiPrivate
             Network
             Qml
             Quick
             QuickControls2
             ShaderTools
             ShaderToolsPrivate
             Test
  OPTIONAL_COMPONENTS Widgets)

qt_standard_project_setup(REQUIRES 6.8)

add_subdirectory(models)
add_subdirectory(storage)

# Library that deals with interfacing with the core.
add_library(
  ui_core
  CpuAccumulatorDriver.cpp
  CpuAccumulatorDriver.h
  RhiComputeEngine.cpp
  RhiComputeEngine.h
  RhiOffscreenContext.cpp
  RhiOffscreenContext.h
  RhiShaderBaker.cpp
  RhiShaderBaker.h
  RhiToneMapper.cpp
  RhiToneMapper.h)
target_link_libraries(ui_core PUBLIC core Qt::Core Qt::Gui Qt6::GuiPrivate
                                     Qt6::ShaderToolsPrivate)

add_library(ui_view SystemView.cpp SystemView.h)
target_link_libraries(
  ui_view
  PUBLIC core
         ui_core
         ui_models
         ui_storage
         Qt::Core
         Qt::Gui
         Qt::Quick)

add_library(ui_utilities Utilities.cpp Utilities.h)
target_link_libraries(ui_utilities PUBLIC Qt::Core)

add_library(ui_inspector DebugInspector.cpp DebugInspector.h)
target_link_libraries(
  ui_inspector
  PUBLIC ui_models
         ui_view
         Qt::Core
         Qt::Gui
         Qt::Network
         Qt::Qml
         Qt::Quick
         Qt::QuickControls2)

# Keep QML module build artifacts in a separate directory so "ChaosKit" module
# outputs do not collide with the "ChaosKit" executable binary on macOS/Linux.
add_subdirectory(ChaosKit "${CMAKE_CURRENT_BINARY_DIR}/qml_targets/ChaosKit")

add_executable(ui_driver_test CpuAccumulatorDriverTest.cpp)
target_link_libraries(ui_driver_test PRIVATE gmock gmock_main ui_core Qt::Core
                                             Qt::Test)
add_test(NAME ui_driver_test COMMAND ui_driver_test)

add_executable(ui_shader_test ShaderBakerTest.cpp)
target_link_libraries(ui_shader_test PRIVATE gmock gmock_main ui_core library
                                             magic_enum Qt::Core)
add_test(NAME ui_shader_test COMMAND ui_shader_test)

add_executable(ui_test SystemViewTest.cpp)
target_link_libraries(
  ui_test
  PRIVATE gmock
          core
          library
          ui_colormapregistry
          ui_models
          ui_storage
          ui_view
          Qt::Core
          Qt::Gui
          Qt::Quick
          Qt::Test)
add_test(NAME ui_test COMMAND ui_test)
set_tests_properties(ui_test PROPERTIES LABELS "gpu")

add_executable(ui_inspector_test DebugInspectorTest.cpp)
target_link_libraries(
  ui_inspector_test
  PRIVATE gmock
          ui_colormapregistry
          ui_inspector
          ui_models
          ui_storage
          Qt::Core
          Qt::Gui
          Qt::Network
          Qt::Qml
          Qt::Quick
          Qt::Test)
add_test(NAME ui_inspector_test COMMAND ui_inspector_test)
set_tests_properties(ui_inspector_test PROPERTIES LABELS "gpu")

# --- Main executable ---

set(ChaosKit_SOURCES
    main.cpp ColorMap.h ColorMapPreviewProvider.cpp ColorMapPreviewProvider.h
    FormulaPreviewProvider.cpp FormulaPreviewProvider.h)

# Custom fonts and SVG icons are embedded as static Qt resources.
qt_add_resources(ChaosKit_SOURCES static.qrc)

if(WIN32)
  list(APPEND ChaosKit_SOURCES chaoskit.rc)
elseif(APPLE)
  set(CHAOSKIT_MACOS_ICON
      "${CMAKE_SOURCE_DIR}/assets/brand/icons/chaoskit.icns")
  set_source_files_properties("${CHAOSKIT_MACOS_ICON}"
                              PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  list(APPEND ChaosKit_SOURCES "${CHAOSKIT_MACOS_ICON}")
endif()

qt_add_executable(ChaosKit WIN32 ${ChaosKit_SOURCES})
set_target_properties(ChaosKit PROPERTIES AUTORCC OFF)
if(APPLE)
  set_target_properties(ChaosKit PROPERTIES MACOSX_BUNDLE_ICON_FILE
                                            chaoskit.icns)
endif()

set(CHAOSKIT_FORM_QML_FILES
    forms/AccumulationEditor.qml
    forms/AstInspector.qml
    forms/BlendContents.qml
    forms/BlendItem.qml
    forms/BlendSettings.qml
    forms/CameraIndicator.qml
    forms/ColorMapEditor.qml
    forms/ColumnRail.qml
    forms/EditorTabButton.qml
    forms/EditorTabs.qml
    forms/ExportImageDialog.qml
    forms/FormulaGallery.qml
    forms/FormulaGroupItem.qml
    forms/FormulaItem.qml
    forms/FormulaList.qml
    forms/FormulaParams.qml
    forms/FormulaPopup.qml
    forms/FormulaSettings.qml
    forms/ImageEditor.qml
    forms/ImageSizeEditor.qml
    forms/LifetimeEditor.qml
    forms/MainMenu.qml
    forms/MainWindow.qml
    forms/ProjectEditor.qml
    forms/StructureEditor.qml
    forms/SystemEditor.qml
    forms/SystemPreview.qml
    forms/SystemSettings.qml
    forms/ToneMappingEditor.qml
    forms/TransformItem.qml
    forms/TransformSettings.qml
    forms/WeightIndicator.qml)

foreach(_form_qml IN LISTS CHAOSKIT_FORM_QML_FILES)
  get_filename_component(_form_name "${_form_qml}" NAME)
  set_source_files_properties("${_form_qml}" PROPERTIES QT_RESOURCE_ALIAS
                                                        "${_form_name}")
endforeach()

qt_add_qml_module(
  ChaosKit
  URI
  ChaosKit.Forms
  VERSION
  1.0
  OUTPUT_DIRECTORY
  "${CMAKE_CURRENT_BINARY_DIR}/qml/ChaosKit/Forms"
  IMPORTS
  TARGET
  ui_style
  QML_FILES
  ${CHAOSKIT_FORM_QML_FILES})

# Expose the style module's generated QRC mappings to ChaosKit's qmlpreview
# response file so live reload tracks edits in both ui/forms/ and ui/ChaosKit/.
get_target_property(_ui_style_qrc_files ui_style _qt_generated_qrc_files)
if(_ui_style_qrc_files)
  set_property(
    TARGET ChaosKit
    APPEND
    PROPERTY _qt_generated_qrc_files ${_ui_style_qrc_files})
endif()

target_compile_definitions(
  ChaosKit PRIVATE $<$<CONFIG:Debug>:QT_QML_DEBUG>
                   $<$<CONFIG:Debug>:CHAOSKIT_ENABLE_UI_INSPECT>)

target_link_libraries(
  ChaosKit
  PRIVATE core
          library
          ui_core
          ui_view
          ui_colormapregistry
          ui_models
          ui_storage
          ui_style
          ui_styleplugin
          ui_utilities
          $<$<CONFIG:Debug>:ui_inspector>
          magic_enum
          qt_qml_models
          Qt::Core
          Qt::Gui
          Qt::Qml
          Qt::Quick
          Qt::QuickControls2)
