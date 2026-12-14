import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

Item {
  id: root

  required property var blend
  property string name
  property string icon: 'blend'
  property color accentColor: 'transparent'
  property bool isCamera: false
  property bool open: false
  property bool allowDelete: false
  property bool allowSolo: false
  property bool isSolo: false
  property bool mutedBySolo: false
  property alias selectedItem: contents.selectedItem

  signal selected()
  signal childSelected(var child)
  signal deleteRequested()
  signal soloToggled()

  implicitHeight: header.height + (open ? contents.height : 0)

  Rectangle {
    id: header
    anchors.top: parent.top
    anchors.left: parent.left
    anchors.right: parent.right
    color: Theme.controlColor(
        hoverHandler.hovered, tapHandler.pressed, selectedItem === blend.self)
    height: layout.implicitHeight + Theme.smallPadding * 2

    HoverHandler {
      id: hoverHandler
    }
    TapHandler {
      id: tapHandler
      onTapped: root.selected()
    }

    RowLayout {
      id: layout
      anchors.left: parent.left
      anchors.right: parent.right
      anchors.top: parent.top
      anchors.margins: Theme.smallPadding
      spacing: Theme.smallPadding

      IconButton {
        icon.color: Theme.onSurfaceHigh
        iconName: 'arrow-down'
        innerOffset: 0
        rotation: open ? 0 : -90

        onClicked: () => {
          open = !open;
        }
      }

      Icon {
        name: root.icon
      }

      Rectangle {
        Layout.preferredWidth: 8
        Layout.preferredHeight: 8
        radius: 4
        color: root.mutedBySolo ? Theme.alpha(root.accentColor, 0.3) : root.accentColor
        visible: root.accentColor.a > 0
      }

      TextLabel {
        Layout.fillWidth: true
        color: (root.mutedBySolo || !blend.enabled) ? Theme.onSurfaceDisabled : Theme.onSurfaceHigh
        text: name || blend.name || 'Untitled Blend'
      }

      Rectangle {
        id: soloBtn
        Layout.preferredWidth: 18
        Layout.preferredHeight: 18
        radius: 4
        visible: root.allowSolo &&
            (root.isSolo || hoverHandler.hovered || selectedItem === blend.self)
        color: root.isSolo
            ? "#fde38a"
            : (soloMouse.containsMouse ? Qt.rgba(1, 1, 1, 0.14) : Qt.rgba(1, 1, 1, 0.06))
        border.color: root.isSolo ? "#fde38a" : Theme.borderColor
        border.width: 1

        Text {
          anchors.centerIn: parent
          text: qsTr("S")
          color: root.isSolo ? "#121212" : Theme.secondary200
          font.family: Theme.fontFamily
          font.pixelSize: 10
          font.weight: Font.Bold
        }

        MouseArea {
          id: soloMouse
          anchors.fill: parent
          hoverEnabled: true
          cursorShape: Qt.PointingHandCursor
          onClicked: root.soloToggled()
        }

        ToolTip.visible: soloMouse.containsMouse
        ToolTip.delay: Theme.toolTipDelay
        ToolTip.text: root.isSolo ? qsTr("Exit solo") : qsTr("Solo blend")
      }

      IconButton {
        iconName: 'trash'
        innerOffset: 0
        visible: allowDelete &&
            (hoverHandler.hovered || selectedItem === blend.self)

        onClicked: () => {
          root.deleteRequested();
        }
      }
    }
  }

  BlendContents {
    id: contents
    anchors.top: header.bottom
    anchors.left: parent.left
    anchors.right: parent.right
    blend: root.blend
    isCamera: root.isCamera
    offset: Theme.smallIconSize + Theme.smallPadding
    visible: open

    onChildClicked: (child) => {
      root.childSelected(child);
    }
    onDeleteRequested: (transform) => {
      if (root.selectedItem === transform) {
        root.selected();
      }

      if (transform === blend.pre) {
        blend.removePre();
      } else if (transform === blend.post) {
        blend.removePost();
      }
    }
  }
}
