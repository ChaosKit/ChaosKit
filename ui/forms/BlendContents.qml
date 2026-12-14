import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

ColumnLayout {
  id: root

  property var blend
  property int offset: 0
  property var selectedItem
  property bool isCamera: false

  signal childClicked(var child)
  signal deleteRequested(var transform)

  function isIdentityMat(m) {
    if (!m || m.length < 6) return true;
    return Math.abs(m[0] - 1) < 1e-3 &&
        Math.abs(m[1]) < 1e-3 &&
        Math.abs(m[2]) < 1e-3 &&
        Math.abs(m[3]) < 1e-3 &&
        Math.abs(m[4] - 1) < 1e-3 &&
        Math.abs(m[5]) < 1e-3;
  }

  function hasWarpTransform() {
    if (blend.pre && !isIdentityMat(blend.pre.matrix)) return true;
    if (!blend.formulas) return false;
    for (let i = 0; i < blend.formulas.count; ++i) {
      const f = blend.formulas.get(i);
      if (f && f.type !== "Linear" && Math.abs(f.weight) > 1e-4) return true;
    }
    return false;
  }

  readonly property bool showWarpSection: hasWarpTransform()

  spacing: 0

  Component {
    id: preItem
    TransformItem {
      name: qsTr('Warp')
      offset: root.offset
      selected: selectedItem === blend.pre
      transformModel: blend.pre

      onClicked: {
        root.childClicked(blend.pre);
      }
      onDeleteClicked: {
        root.deleteRequested(blend.pre);
      }
    }
  }
  Loader {
    Layout.fillWidth: true
    // The tinyPadding at the end is to make the size equal to the placeholder.
    Layout.preferredHeight:
        Theme.smallIconSize + Theme.smallPadding * 2 + Theme.tinyPadding * 2
    active: !!blend.pre
    sourceComponent: preItem
    visible: root.showWarpSection && !!blend.pre
  }
  ItemPlaceholder {
    Layout.bottomMargin: Theme.tinyPadding
    Layout.fillWidth: true
    Layout.leftMargin: offset
    Layout.rightMargin: Theme.smallPadding
    Layout.topMargin: Theme.tinyPadding
    text: qsTr('Add warp')
    visible: root.showWarpSection && !blend.pre

    onClicked: {
      blend.addPre();
    }
  }

  FormulaGroupItem {
    Layout.fillWidth: true
    formulas: blend.formulas
    offset: root.offset
    selected: selectedItem === blend.formulas

    onClicked: {
      root.childClicked(blend.formulas);
    }
  }

  Component {
    id: postItem
    TransformItem {
      name: qsTr('Stage')
      offset: root.offset
      selected: selectedItem === blend.post
      transformModel: blend.post

      onClicked: {
        root.childClicked(blend.post);
      }
      onDeleteClicked: {
        root.deleteRequested(blend.post);
      }
    }
  }
  Loader {
    Layout.fillWidth: true
    // The tinyPadding at the end is to make the size equal to the placeholder.
    Layout.preferredHeight:
        Theme.smallIconSize + Theme.smallPadding * 2 + Theme.tinyPadding * 2
    active: !!blend.post
    sourceComponent: postItem
    visible: !!blend.post
  }
  ItemPlaceholder {
    Layout.bottomMargin: Theme.tinyPadding
    Layout.fillWidth: true
    Layout.leftMargin: offset
    Layout.rightMargin: Theme.smallPadding
    Layout.topMargin: Theme.tinyPadding
    text: qsTr('Add stage')
    visible: !blend.post

    onClicked: {
      blend.addPost();
    }
  }
}
