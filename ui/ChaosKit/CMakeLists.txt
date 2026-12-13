set_source_files_properties(Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_library(ui_style STATIC)

qt_add_qml_module(
  ui_style
  URI
  ChaosKit
  VERSION
  1.0
  OUTPUT_DIRECTORY
  "${CMAKE_BINARY_DIR}/ui/qml/ChaosKit"
  SOURCES
  QmlTypes.h
  QML_FILES
  ApplicationWindow.qml
  Button.qml
  CheckBox.qml
  Chip.qml
  CollapsibleHeading.qml
  ComboBox.qml
  Fab.qml
  Heading.qml
  Icon.qml
  IconButton.qml
  ItemDelegate.qml
  ItemPlaceholder.qml
  Label.qml
  NumberField.qml
  OutlinedButton.qml
  Popup.qml
  RadioButton.qml
  RoundButton.qml
  Separator.qml
  Slider.qml
  Snackbar.qml
  SpinBox.qml
  Subheading.qml
  Switch.qml
  TabBar.qml
  TabButton.qml
  TextArea.qml
  TextField.qml
  TextLabel.qml
  Theme.qml
  ToolTip.qml)

target_link_libraries(
  ui_style
  PUBLIC ui_utilities
         ui_view
         Qt::Core
         Qt::Gui
         Qt::Qml
         Qt::Quick
         Qt::QuickControls2)
