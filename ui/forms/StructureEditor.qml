import QtQml
import QtQml.Models
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

Column {
  id: root

  required property var system
  property var selectedPath
  readonly property var blendColors: ["#fde38a", "#5ce1e6", "#ff7b72", "#c084fc", "#6ee7b7"]

  signal selectionChanged(var path)

  width: parent.width

  function getSelectedLeaf() {
    return root.selectedPath[root.selectedPath.length - 1];
  }

  Rectangle {
    id: header
    anchors.left: parent.left
    anchors.right: parent.right
    color: Theme.controlColor(
        hoverHandler.hovered, tapHandler.pressed, getSelectedLeaf() === system)
    height: layout.implicitHeight + Theme.smallPadding * 2

    HoverHandler {
      id: hoverHandler
    }
    TapHandler {
      id: tapHandler
      onTapped: () => root.selectionChanged([system])
    }

    RowLayout {
      id: layout
      width: parent.width
      spacing: Theme.smallPadding
      y: Theme.smallPadding

      Icon {
        Layout.leftMargin: Theme.smallPadding
        name: 'solar-system'
      }

      TextLabel {
        Layout.fillWidth: true
        text: 'System'
      }
    }
  }

  Repeater {
    model: system.blends
    delegate: BlendItem {
      required property var model
      required property int index

      allowDelete: true
      allowSolo: true
      isSolo: system.isolatedBlendIndex === index
      mutedBySolo: system.isolatedBlendIndex >= 0 && system.isolatedBlendIndex !== index
      accentColor: root.blendColors[index % root.blendColors.length]
      blend: model.self
      selectedItem: getSelectedLeaf()
      width: parent.width

      onSelected: () => {
        root.selectionChanged([system, model.self]);
      }
      onChildSelected: (child) => {
        root.selectionChanged([system, model.self, child]);
      }
      onDeleteRequested: () => {
        root.selectionChanged([system]);
        system.deleteBlendAt(index);
      }
      onSoloToggled: () => {
        system.isolatedBlendIndex = (system.isolatedBlendIndex === index) ? -1 : index;
      }
    }
  }

  Item {
    anchors.left: parent.left
    anchors.right: parent.right
    height: addBlend.implicitHeight + Theme.smallPadding * 2

    ItemPlaceholder {
      id: addBlend
      anchors.fill: parent
      anchors.margins: Theme.smallPadding
      text: 'Add blend'

      onClicked: () => {
        system.addBlend();
      }
    }
  }

  BlendItem {
    blend: system.cameraBlend
    icon: 'camera-video'
    isCamera: true
    name: 'Camera'
    selectedItem: getSelectedLeaf()
    width: parent.width

    onSelected: () => {
      root.selectionChanged([system, system.cameraBlend]);
    }
    onChildSelected: (child) => {
      root.selectionChanged([system, system.cameraBlend, child]);
    }
  }
}
