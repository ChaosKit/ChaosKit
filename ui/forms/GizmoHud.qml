import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

Item {
  id: root

  property string activeTool: "transform"
  property real zoom: 1.0
  property bool altHeld: false
  property bool snapHeld: false
  property var activeBlend: null
  property int activeBlendIndex: -1
  property bool isCameraTarget: false
  property bool activeBlendHasWarp: false
  property string stage: "pre"
  property bool xrayEnabled: false
  property color activeBlendColor: "#fde38a"
  property bool canUndo: false

  signal stageSelected(string nextStage)
  signal xrayToggled()
  signal inspectOrbitRequested()
  signal fitCameraRequested()
  signal zoomToFitRequested()
  signal zoomTo100Requested()
  signal undoRequested()
  signal presetSelected(string name)

  readonly property string snapKeyLabel: Qt.platform.os === "osx" ? "⌘" : "Ctrl"
  readonly property bool showStageToggle: root.activeTool === "transform" &&
      !root.isCameraTarget && root.activeBlend !== null && root.activeBlendHasWarp
  readonly property bool showXrayToggle: !root.isCameraTarget &&
      root.activeBlend !== null && root.activeBlendIndex >= 0

  property string healthStatus: "healthy"
  property string healthMessage: qsTr("Healthy")

  function refreshHealth() {
    const h = overlayHelper.evaluateHealth();
    healthStatus = h.status || "healthy";
    healthMessage = h.message || qsTr("Healthy");
  }

  Timer {
    id: healthDebounce
    interval: 120
    repeat: false
    onTriggered: root.refreshHealth()
  }

  Connections {
    target: projectModel
    function onProjectChanged() { healthDebounce.restart(); }
    function onWidthChanged() { healthDebounce.restart(); }
    function onHeightChanged() { healthDebounce.restart(); }
  }

  Connections {
    target: projectModel.system
    function onVisuallyChanged() { healthDebounce.restart(); }
  }

  Component.onCompleted: refreshHealth()

  // Minimal Top-Left Prototype Controls (Undo + Sample Picker only)
  Row {
    id: topHud
    anchors.top: parent.top
    anchors.left: parent.left
    anchors.margins: Theme.units(3)
    spacing: Theme.units(2)

    Rectangle {
      height: 28
      width: undoLabel.implicitWidth + 18
      radius: 8
      opacity: root.canUndo ? 1.0 : 0.45
      color: undoHover.hovered && root.canUndo
          ? Qt.rgba(0.16, 0.16, 0.20, 0.92)
          : Qt.rgba(0.07, 0.07, 0.09, 0.84)
      border.color: Qt.rgba(1, 1, 1, 0.15)
      border.width: 1

      Text {
        id: undoLabel
        anchors.centerIn: parent
        text: qsTr("Undo")
        color: Theme.secondary200
        font.family: Theme.fontFamily
        font.pixelSize: 12
        font.weight: Font.Medium
      }

      HoverHandler { id: undoHover }
      TapHandler {
        enabled: root.canUndo
        onTapped: root.undoRequested()
      }
    }

    ComboBox {
      id: presetCombo
      width: 150
      height: 28
      model: overlayHelper.prototypePresetNames()
      onActivated: root.presetSelected(currentText)
    }
  }

  // Extended Bottom Status Bar
  Rectangle {
    id: statusBar
    objectName: "statusBar"
    anchors.left: parent.left
    anchors.right: parent.right
    anchors.bottom: parent.bottom
    height: 28
    color: Theme.backgroundColor

    Rectangle {
      anchors.top: parent.top
      anchors.left: parent.left
      anchors.right: parent.right
      height: 1
      color: Theme.borderColor
    }

    RowLayout {
      anchors.fill: parent
      anchors.leftMargin: Theme.units(3)
      anchors.rightMargin: Theme.units(3)
      spacing: Theme.units(2)

      Label {
        id: zoomLabel
        objectName: "zoomLabel"
        Layout.alignment: Qt.AlignVCenter
        font.pointSize: Theme.captionFontSize
        font.letterSpacing: Theme.letterSpacing(Theme.captionFontSize)
        font.weight: Font.DemiBold
        text: qsTr("Zoom: %1%").arg((root.zoom * 100).toFixed(0))
      }

      Row {
        Layout.alignment: Qt.AlignVCenter
        spacing: Theme.units(2)
        visible: root.activeTool === "pan"

        Text {
          text: qsTr("Fit")
          color: fitViewHover.hovered ? "#fde38a" : Theme.onSurfaceMedium
          font.family: Theme.fontFamily
          font.pixelSize: 11
          font.weight: Font.Medium
          HoverHandler { id: fitViewHover; cursorShape: Qt.PointingHandCursor }
          TapHandler { onTapped: root.zoomToFitRequested() }
        }

        Text {
          text: qsTr("100%")
          color: zoom100Hover.hovered ? "#fde38a" : Theme.onSurfaceMedium
          font.family: Theme.fontFamily
          font.pixelSize: 11
          font.weight: Font.Medium
          HoverHandler { id: zoom100Hover; cursorShape: Qt.PointingHandCursor }
          TapHandler { onTapped: root.zoomTo100Requested() }
        }
      }

      Rectangle {
        Layout.preferredWidth: 1
        Layout.preferredHeight: 12
        Layout.alignment: Qt.AlignVCenter
        color: Theme.borderColor
        visible: root.showStageToggle
      }

      // Left-aligned Warp | Stage toggle (stationary, never shifts with text)
      Rectangle {
        Layout.preferredHeight: 20
        Layout.preferredWidth: stageRow.implicitWidth + 4
        Layout.alignment: Qt.AlignVCenter
        radius: 5
        visible: root.showStageToggle
        color: Qt.rgba(1, 1, 1, 0.06)
        border.color: Theme.borderColor
        border.width: 1

        Row {
          id: stageRow
          anchors.centerIn: parent
          spacing: 2

          Rectangle {
            height: 16
            width: warpLbl.implicitWidth + 10
            radius: 3
            color: root.stage === "pre" ? "#fde38a" : "transparent"
            Text {
              id: warpLbl
              anchors.centerIn: parent
              text: qsTr("Warp")
              color: root.stage === "pre" ? "#121212" : Theme.secondary300
              font.family: Theme.fontFamily
              font.pixelSize: 10
              font.weight: root.stage === "pre" ? Font.DemiBold : Font.Normal
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: root.stageSelected("pre") }
          }

          Rectangle {
            height: 16
            width: stageLbl.implicitWidth + 10
            radius: 3
            color: root.stage === "post" ? "#d8b4fe" : "transparent"
            Text {
              id: stageLbl
              anchors.centerIn: parent
              text: qsTr("Stage")
              color: root.stage === "post" ? "#121212" : Theme.secondary300
              font.family: Theme.fontFamily
              font.pixelSize: 10
              font.weight: root.stage === "post" ? Font.DemiBold : Font.Normal
            }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
            TapHandler { onTapped: root.stageSelected("post") }
          }
        }
      }

      Rectangle {
        Layout.preferredWidth: 1
        Layout.preferredHeight: 12
        Layout.alignment: Qt.AlignVCenter
        color: Theme.borderColor
        visible: root.showXrayToggle && !root.showStageToggle
      }

      // Blend X-Ray toggle pill (highlights selected blend's pixel contribution)
      Rectangle {
        objectName: "xrayToggle"
        Layout.preferredHeight: 20
        Layout.preferredWidth: xrayRow.implicitWidth + 12
        Layout.alignment: Qt.AlignVCenter
        radius: 5
        visible: root.showXrayToggle
        color: root.xrayEnabled
            ? root.activeBlendColor
            : (xrayHover.hovered ? Qt.rgba(1, 1, 1, 0.12) : Qt.rgba(1, 1, 1, 0.06))
        border.color: root.xrayEnabled ? root.activeBlendColor : Theme.borderColor
        border.width: 1

        Row {
          id: xrayRow
          anchors.centerIn: parent
          spacing: 5

          Rectangle {
            width: 6
            height: 6
            radius: 3
            anchors.verticalCenter: parent.verticalCenter
            color: root.xrayEnabled ? "#121212" : root.activeBlendColor
          }

          Text {
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("X-Ray")
            color: root.xrayEnabled ? "#121212" : Theme.secondary200
            font.family: Theme.fontFamily
            font.pixelSize: 10
            font.weight: root.xrayEnabled ? Font.DemiBold : Font.Medium
          }
        }

        HoverHandler {
          id: xrayHover
          cursorShape: Qt.PointingHandCursor
        }
        TapHandler {
          onTapped: root.xrayToggled()
        }
        ToolTip.visible: xrayHover.hovered
        ToolTip.delay: Theme.toolTipDelay
        ToolTip.text: qsTr("Blend X-Ray — highlight pixels contributed by the selected blend (X)")
      }

      Rectangle {
        Layout.preferredWidth: 1
        Layout.preferredHeight: 12
        Layout.alignment: Qt.AlignVCenter
        color: Theme.borderColor
      }

      Text {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.alignment: Qt.AlignVCenter
        elide: Text.ElideRight
        font.family: Theme.fontFamily
        font.pixelSize: 11
        color: root.activeTool === "transform" && (root.altHeld || root.snapHeld)
            ? "#fde38a"
            : Theme.onSurfaceMedium
        text: root.activeTool === "transform"
            ? (root.altHeld && root.snapHeld
                ? qsTr("Free shear + snap")
                : root.altHeld
                  ? qsTr("Free shear (Alt)")
                  : root.snapHeld
                    ? qsTr("Snap (%1)").arg(root.snapKeyLabel)
                    : qsTr("%1: snap · Alt: shear · Space: pan").arg(root.snapKeyLabel))
            : (root.activeTool === "probe"
                ? qsTr("Click or drag to inspect orbit · Space: pan")
                : qsTr("Drag: pan · Scroll / Pinch: zoom"))
      }

      Row {
        Layout.alignment: Qt.AlignVCenter
        spacing: 6
        visible: root.healthStatus !== "healthy"

        Rectangle {
          width: 6
          height: 6
          radius: 3
          anchors.verticalCenter: parent.verticalCenter
          color: root.healthStatus === "escaping" ? "#f87171" : "#fbbf24"
        }

        Text {
          anchors.verticalCenter: parent.verticalCenter
          text: root.healthMessage
          color: "#fde38a"
          font.family: Theme.fontFamily
          font.pixelSize: 11
        }

        Text {
          anchors.verticalCenter: parent.verticalCenter
          visible: root.healthStatus === "offscreen"
          text: qsTr("[Fit]")
          color: "#fa9621"
          font.family: Theme.fontFamily
          font.pixelSize: 11
          font.weight: Font.DemiBold
          HoverHandler { cursorShape: Qt.PointingHandCursor }
          TapHandler { onTapped: root.fitCameraRequested() }
        }

        Text {
          anchors.verticalCenter: parent.verticalCenter
          visible: root.healthStatus === "collapsed" && root.activeTool !== "probe"
          text: qsTr("[Inspect]")
          color: "#fa9621"
          font.family: Theme.fontFamily
          font.pixelSize: 11
          font.weight: Font.DemiBold
          HoverHandler { cursorShape: Qt.PointingHandCursor }
          TapHandler { onTapped: root.inspectOrbitRequested() }
        }
      }
    }
  }
}
