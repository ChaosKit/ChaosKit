import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

RowLayout {
  id: root

  property QtObject systemView: null
  property var selectedPath: [projectModel.system]
  readonly property bool opened: tabs.currentIndex >= 0
  property alias currentIndex: tabs.currentIndex

  signal selectionChanged(var path)

  spacing: 0

  Separator {
    direction: Separator.Direction.Vertical
    visible: tabs.currentIndex >= 0
  }
  Rectangle {
    Layout.fillHeight: true
    Layout.preferredWidth: 250
    color: Theme.backgroundColor
    visible: tabs.currentIndex >= 0

    StackLayout {
      anchors.fill: parent
      currentIndex: tabs.currentIndex

      SystemEditor {
        objectName: "systemEditor"
        selectedPath: root.selectedPath
        onSelectionChanged: (path) => root.selectionChanged(path)
      }
      ImageEditor {
        objectName: "imageEditor"
        systemView: root.systemView
      }
    }
  }
  Separator {
    direction: Separator.Direction.Vertical
  }
  EditorTabs {
    id: tabs
    objectName: "editorTabs"
    Layout.alignment: Qt.AlignTop
    Layout.fillHeight: true
  }
}
