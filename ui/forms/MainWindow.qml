import Qt.labs.platform
import QtQml
import QtQuick
import QtQuick.Controls
import ChaosKit

ApplicationWindow {
  id: mainWindow
  property var selectedPath: initialSelectionPath()
  property string activeTool: "transform"
  property bool spacePanning: false
  property bool altHeld: false
  property bool snapHeld: false
  readonly property string effectiveTool: spacePanning ? "pan" : activeTool
  property string transformStage: "pre"
  property bool xrayEnabled: false
  property var undoStack: []
  readonly property var blendColors: ["#fde38a", "#5ce1e6", "#ff7b72", "#c084fc", "#6ee7b7"]

  readonly property bool textInputFocused: (
      activeFocusItem !== null &&
      (activeFocusItem.toString().indexOf("TextField") >= 0 ||
       activeFocusItem.toString().indexOf("TextInput") >= 0 ||
       activeFocusItem.toString().indexOf("SpinBox") >= 0 ||
       activeFocusItem.toString().indexOf("NumberField") >= 0))

  readonly property var activeBlend: (
      selectedPath && selectedPath.length >= 2 && selectedPath[1] &&
      selectedPath[1].objectName === "blend")
      ? selectedPath[1]
      : null
  readonly property bool isCameraTarget: activeBlend === projectModel.system.cameraBlend
  readonly property int activeBlendIndex: (!isCameraTarget && activeBlend)
      ? projectModel.system.blends.indexOf(activeBlend)
      : -1
  readonly property color activeBlendColor: activeBlendIndex >= 0
      ? blendColors[activeBlendIndex % blendColors.length]
      : "#fde38a"
  readonly property bool activeBlendHasWarp: activeBlend && !isCameraTarget
      ? gizmoOverlay.blendHasWarp(activeBlend)
      : false

  objectName: "mainWindow"
  height: 768
  title: `${projectModel.modified ? '*' : ''}${projectModel.name} — ChaosKit`
  visible: true
  width: 1024

  onActiveChanged: {
    if (!active) {
      spacePanning = false;
      altHeld = false;
      snapHeld = false;
    }
  }
  Component.onCompleted: stageBackdrop.forceActiveFocus()

  function initialSelectionPath() {
    const sys = projectModel.system;
    if (sys && sys.blends && sys.blends.count > 0) {
      return [sys, sys.blends.get(0)];
    }
    return [sys];
  }

  function applySelectionPath(path) {
    selectedPath = path;
    if (!path || path.length < 2) return;
    const blend = path[1];
    const leaf = path[path.length - 1];
    if (blend && leaf && leaf.objectName === "transform") {
      if (leaf === blend.pre) transformStage = "pre";
      else if (leaf === blend.post) transformStage = "post";
    } else if (blend === projectModel.system.cameraBlend) {
      transformStage = "post";
    } else if (blend && !gizmoOverlay.blendHasWarp(blend)) {
      transformStage = "post";
    }
  }

  function setTransformStage(nextStage) {
    transformStage = nextStage;
    if (selectedPath && selectedPath.length >= 3 && activeBlend &&
        selectedPath[2] && selectedPath[2].objectName === "transform") {
      if (nextStage === "pre" && activeBlend.pre) {
        selectedPath = [projectModel.system, activeBlend, activeBlend.pre];
      } else if (nextStage === "post" && activeBlend.post) {
        selectedPath = [projectModel.system, activeBlend, activeBlend.post];
      } else {
        selectedPath = [projectModel.system, activeBlend];
      }
    }
  }

  function pushUndoSnapshot(snapshot) {
    const next = undoStack.slice(-39);
    next.push(snapshot);
    undoStack = next;
  }

  function performUndo() {
    if (undoStack.length === 0) return;
    const next = undoStack.slice();
    const snap = next.pop();
    undoStack = next;
    if (!snap || !snap.blend) return;

    if (!snap.existed) {
      if (snap.stage === "post") snap.blend.removePost();
      else snap.blend.removePre();
    } else {
      let t = snap.stage === "post" ? snap.blend.post : snap.blend.pre;
      if (!t) {
        if (snap.stage === "post") snap.blend.addPost();
        else snap.blend.addPre();
        t = snap.stage === "post" ? snap.blend.post : snap.blend.pre;
      }
      if (t && snap.matrix && snap.matrix.length >= 6) {
        const m = snap.matrix;
        t.setMatrix(m[0], m[1], m[2], m[3], m[4], m[5]);
      }
    }
    gizmoOverlay.gridDirty = true;
    gizmoOverlay.orbitDirty = true;
    gizmoOverlay.requestOverlayPaint();
  }

  Shortcut {
    sequences: [StandardKey.Undo]
    onActivated: mainWindow.performUndo()
  }
  Shortcut {
    sequence: "H"
    enabled: !mainWindow.textInputFocused
    onActivated: mainWindow.activeTool = "pan"
  }
  Shortcut {
    sequence: "T"
    enabled: !mainWindow.textInputFocused
    onActivated: mainWindow.activeTool = "transform"
  }
  Shortcut {
    sequence: "O"
    enabled: !mainWindow.textInputFocused
    onActivated: mainWindow.activeTool = "probe"
  }
  Shortcut {
    sequence: "X"
    enabled: !mainWindow.textInputFocused
    onActivated: mainWindow.xrayEnabled = !mainWindow.xrayEnabled
  }
  Shortcut {
    sequence: "Escape"
    enabled: !mainWindow.textInputFocused
    onActivated: mainWindow.activeTool = "pan"
  }

  Snackbar {
    id: snackbar
    objectName: "snackbar"
  }

  function openSnackbar(text) {
    snackbar.text = text;
    snackbar.open();
  }

  Connections {
    target: projectModel

    function onFileIoFailed(error) {
      openSnackbar(error);
    }

    function onProjectChanged() {
      mainWindow.undoStack = [];
      const path = mainWindow.initialSelectionPath();
      mainWindow.selectedPath = path;
      if (path.length >= 2 && path[1] && gizmoOverlay.blendHasWarp(path[1])) {
        mainWindow.transformStage = "pre";
      } else {
        mainWindow.transformStage = "post";
      }
    }
  }

  // qmllint disable incompatible-type unqualified
  Connections {
    target: systemPreview

    function onWarningEmitted(warning) {
      openSnackbar(warning);
    }

    function onImageExportSucceeded(filePath) {
      openSnackbar("Image exported");
      console.log("Exported image to", filePath);
    }

    function onImageExportFailed(filePath, error) {
      openSnackbar("Failed to export image");
      console.error("Could not export image to", filePath, error);
    }
  }
  // qmllint enable incompatible-type unqualified

  FileDialog {
    id: openDialog

    acceptLabel: 'Open'
    fileMode: FileDialog.OpenFile
    nameFilters: ["ChaosKit files (*.ck)"]
    options: FileDialog.ReadOnly

    onAccepted: {
      projectModel.loadFromUrl(file);
    }
  }
  FileDialog {
    id: saveDialog

    acceptLabel: 'Save'
    defaultSuffix: 'ck'
    fileMode: FileDialog.SaveFile
    nameFilters: ["ChaosKit files (*.ck)"]

    onAccepted: {
      if (projectModel.saveToUrl(file)) {
        openSnackbar("File saved");
      }
    }
  }
  ExportImageDialog {
    id: exportImageDialog
    onAccepted: {
      const fileName = Utilities.urlToLocalPath(file);
      systemPreview.exportImage(fileName);
    }
  }

  MainMenu {
    onNewTriggered: {
      projectModel.reset();
    }
    onOpen: {
      openDialog.open()
    }
    onSave: {
      if (projectModel.fileUrl == "") {
        saveDialog.open();
      } else if (projectModel.saveToUrl(projectModel.fileUrl)) {
        openSnackbar("File saved");
      }
    }
    onSaveAs: {
      saveDialog.open()
    }
    onExportImage: {
      exportImageDialog.open()
    }
  }

  Rectangle {
    id: stageBackdrop
    anchors {
      top: parent.top
      bottom: parent.bottom
      bottomMargin: 28
      left: parent.left
      right: projectEditor.left
    }
    clip: true
    color: Theme.backgroundColor
    focus: true

    Keys.onPressed: (event) => {
      if (event.key === Qt.Key_Alt) {
        mainWindow.altHeld = true;
      } else if (event.key === Qt.Key_Control) {
        mainWindow.snapHeld = true;
      } else if (event.key === Qt.Key_Space && !event.isAutoRepeat && !mainWindow.textInputFocused) {
        mainWindow.spacePanning = true;
        event.accepted = true;
      }
    }
    Keys.onReleased: (event) => {
      if (event.key === Qt.Key_Alt) {
        mainWindow.altHeld = false;
      } else if (event.key === Qt.Key_Control) {
        mainWindow.snapHeld = false;
      } else if (event.key === Qt.Key_Space && !event.isAutoRepeat) {
        mainWindow.spacePanning = false;
        event.accepted = true;
      }
    }

    HoverHandler {
      cursorShape: mainWindow.effectiveTool === "pan"
          ? (stagePanHandler.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
          : Qt.ArrowCursor
    }

    TapHandler {
      onPressedChanged: {
        if (pressed) stageBackdrop.forceActiveFocus();
      }
    }

    DragHandler {
      id: stagePanHandler
      target: null
      grabPermissions: PointerHandler.ApprovesTakeOverByAnything

      property real initialTranslationX: 0
      property real initialTranslationY: 0
      onActiveChanged: {
        if (active) {
          stageBackdrop.forceActiveFocus();
          initialTranslationX = systemPreview.translationX;
          initialTranslationY = systemPreview.translationY;
        }
      }
      onTranslationChanged: {
        systemPreview.translationX = initialTranslationX + translation.x;
        systemPreview.translationY = initialTranslationY + translation.y;
      }
    }

    PinchHandler {
      target: null
      minimumRotation: 0
      maximumRotation: 0

      property real initialZoom: 1
      onActiveChanged: {
        if (active) {
          initialZoom = systemPreview.zoom / activeScale;
        }
      }
      onActiveScaleChanged: {
        systemPreview.zoom = Math.max(0.05, Math.min(32, initialZoom * activeScale));
      }
    }

    WheelHandler {
      target: null
      onWheel: (event) => {
        const delta = event.angleDelta.y;
        if (delta === 0) return;
        const factor = Math.pow(1.0015, delta);
        systemPreview.zoom = Math.max(0.05, Math.min(32, systemPreview.zoom * factor));
      }
    }

    SystemPreview {
      id: systemPreview
      objectName: "systemPreview"
      anchors.centerIn: parent
      navigationEnabled: false
      xrayEnabled: mainWindow.xrayEnabled
      xrayBlendIndex: mainWindow.isCameraTarget ? -1 : mainWindow.activeBlendIndex
      xrayTintColor: mainWindow.activeBlendColor

      Component.onCompleted: {
        running = true;
      }
    }
  }

  GizmoOverlay {
    id: gizmoOverlay
    objectName: "gizmoOverlay"
    anchors {
      top: parent.top
      bottom: parent.bottom
      bottomMargin: 28
      left: parent.left
      right: projectEditor.left
    }
    backdropItem: stageBackdrop
    preview: systemPreview
    activeTool: mainWindow.effectiveTool
    altHeld: mainWindow.altHeld
    snapHeld: mainWindow.snapHeld
    activeBlend: mainWindow.activeBlend
    activeBlendIndex: mainWindow.activeBlendIndex
    isCameraTarget: mainWindow.isCameraTarget
    stage: mainWindow.transformStage

    onCanvasPressed: stageBackdrop.forceActiveFocus()
    onStageToggleRequested: (nextStage) => mainWindow.setTransformStage(nextStage)
    onUndoSnapshotRequested: (snapshot) => mainWindow.pushUndoSnapshot(snapshot)
  }

  GizmoHud {
    id: gizmoHud
    objectName: "gizmoHud"
    z: 5
    anchors {
      top: parent.top
      bottom: parent.bottom
      left: parent.left
      right: projectEditor.left
    }
    activeTool: mainWindow.activeTool
    zoom: systemPreview.zoom
    altHeld: mainWindow.altHeld
    snapHeld: mainWindow.snapHeld
    activeBlend: mainWindow.activeBlend
    activeBlendIndex: mainWindow.activeBlendIndex
    isCameraTarget: mainWindow.isCameraTarget
    activeBlendHasWarp: mainWindow.activeBlendHasWarp
    stage: mainWindow.transformStage
    xrayEnabled: mainWindow.xrayEnabled
    activeBlendColor: mainWindow.activeBlendColor
    canUndo: mainWindow.undoStack.length > 0

    onStageSelected: (nextStage) => { mainWindow.setTransformStage(nextStage); stageBackdrop.forceActiveFocus(); }
    onXrayToggled: { mainWindow.xrayEnabled = !mainWindow.xrayEnabled; stageBackdrop.forceActiveFocus(); }
    onInspectOrbitRequested: {
      mainWindow.activeTool = "probe";
      gizmoOverlay.orbitOriginX = 0.25;
      gizmoOverlay.orbitOriginY = 0.25;
      gizmoOverlay.orbitDirty = true;
      gizmoOverlay.requestOverlayPaint();
      stageBackdrop.forceActiveFocus();
    }
    onFitCameraRequested: {
      const cam = projectModel.system.cameraBlend;
      const existed = !!cam.post;
      const prevMat = cam.post ? cam.post.matrix.slice() : [1, 0, 0, 0, 1, 0];
      if (overlayHelper.autoFrameCamera()) {
        mainWindow.pushUndoSnapshot({
          blend: cam,
          stage: "post",
          existed: existed,
          matrix: prevMat
        });
      }
      stageBackdrop.forceActiveFocus();
    }
    onZoomToFitRequested: { systemPreview.zoomToFit(); stageBackdrop.forceActiveFocus(); }
    onZoomTo100Requested: { systemPreview.zoomTo100(); stageBackdrop.forceActiveFocus(); }
    onUndoRequested: { mainWindow.performUndo(); stageBackdrop.forceActiveFocus(); }
    onPresetSelected: (name) => {
      overlayHelper.loadPrototypePreset(name);
      stageBackdrop.forceActiveFocus();
    }
  }

  // Compact Floating Pill Tool Selector on the left edge
  Rectangle {
    id: toolPill
    objectName: "toolPill"
    z: 10
    anchors {
      left: parent.left
      leftMargin: Theme.units(3)
      verticalCenter: parent.verticalCenter
    }
    width: 44
    height: toolButtonsCol.implicitHeight + 8
    radius: 22
    color: Qt.rgba(0.07, 0.07, 0.09, 0.86)
    border.color: Qt.rgba(1, 1, 1, 0.14)
    border.width: 1

    Column {
      id: toolButtonsCol
      anchors.centerIn: parent
      spacing: 4

      Repeater {
        model: [
          { id: "pan", icon: "move", tip: qsTr("Pan & Zoom (H / Hold Space)") },
          { id: "transform", icon: "transform", tip: qsTr("Transform Gizmo (T)") },
          { id: "probe", icon: "solar-system", tip: qsTr("Orbit Probe (O)") }
        ]

        delegate: Rectangle {
          required property var modelData
          readonly property bool isActive: mainWindow.effectiveTool === modelData.id

          objectName: `tool_${modelData.id}`
          width: 36
          height: 36
          radius: 18
          color: isActive
              ? "#fde38a"
              : (btnHover.hovered ? Qt.rgba(1, 1, 1, 0.10) : "transparent")

          Icon {
            anchors.centerIn: parent
            name: parent.modelData.icon
            size: 18
            tint: parent.isActive ? "#121212" : Theme.secondary200
          }

          HoverHandler {
            id: btnHover
          }
          TapHandler {
            onTapped: {
              mainWindow.activeTool = parent.modelData.id;
              stageBackdrop.forceActiveFocus();
            }
          }

          ToolTip.visible: btnHover.hovered
          ToolTip.delay: Theme.toolTipDelay
          ToolTip.text: modelData.tip
        }
      }
    }
  }

  ProjectEditor {
    id: projectEditor
    objectName: "projectEditor"
    z: 10
    // qmllint disable incompatible-type unqualified
    systemView: systemPreview
    // qmllint enable incompatible-type unqualified
    selectedPath: mainWindow.selectedPath
    onSelectionChanged: (path) => mainWindow.applySelectionPath(path)
    anchors.top: parent.top
    anchors.right: parent.right
    anchors.bottom: parent.bottom
  }

  OutlinedButton {
    id: debugSourceButton
    objectName: "debugSourceButton"
    z: 6

    anchors.bottom: parent.bottom
    anchors.left: parent.left
    anchors.bottomMargin: 28 + Theme.units(2)
    anchors.leftMargin: Theme.units(3)

    text: "Debug Source"

    onClicked: {
      astInspectorLoader.active = true;
    }

    Loader {
      id: astInspectorLoader
      objectName: "astInspectorLoader"
      active: false
      sourceComponent: AstInspector {
        anchors.centerIn: Overlay.overlay
        modelSource: projectModel.system.modelSource
        astSource: projectModel.system.astSource

        onClosed: {
          astInspectorLoader.active = false;
        }
      }
    }
  }

  OutlinedButton {
    id: pauseButton
    objectName: "pauseButton"
    z: 6

    anchors.bottom: debugSourceButton.bottom
    anchors.left: debugSourceButton.right
    anchors.leftMargin: Theme.padding

    text: systemPreview.running ? "Pause" : "Run"
    icon.source: systemPreview.running ? "qrc:/icons/pause.svg" : "qrc:/icons/play.svg"

    onClicked: {
      systemPreview.running = !systemPreview.running
    }
  }
}
