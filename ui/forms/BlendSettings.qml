import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

ScrollView {
  id: root

  required property var blend

  // The parameter of the coloring method. Updated in real time from the slider
  // and synced periodically with the model for performance.
  property real colorParameter: 0

  // Syncs the parameter value from the model.
  function syncParameterFromBlend() {
    if (root.colorParameter != blend.coloringMethod.parameter) {
      root.colorParameter = blend.coloringMethod.parameter;
    }
  }

  clip: true
  contentWidth: availableWidth

  onBlendChanged: () => {
    syncParameterFromBlend();
  }

  Component.onCompleted: () => {
    // Initial sync from the model.
    colorParameter = blend.coloringMethod.parameter;
  }

  Connections {
    target: blend.coloringMethod

    function onParameterChanged() {
      syncParameterFromBlend();
    }
  }

  Timer {
    id: parameterUpdateDebouncer
    interval: 200

    onTriggered: () => {
      // Store the local value in the model.
      blend.coloringMethod.parameter = root.colorParameter;
    }
  }

  ColumnLayout {
    anchors.top: parent.top
    anchors.topMargin: Theme.padding
    spacing: 0
    width: root.availableWidth

    Heading {
      text: root.blend.isCamera ? 'Camera Settings' : 'Blend Settings'
      Layout.leftMargin: Theme.padding
    }

    GridLayout {
      Layout.fillWidth: true
      Layout.leftMargin: Theme.padding
      Layout.rightMargin: Theme.padding
      Layout.topMargin: Theme.largePadding
      columns: 2
      columnSpacing: Theme.padding
      rowSpacing: Theme.padding

      TextLabel {
        text: 'Enabled'
        visible: !root.blend.isCamera
      }
      Switch {
        checked: blend.enabled
        visible: !root.blend.isCamera
        Layout.alignment: Qt.AlignRight

        onToggled: () => {
          blend.enabled = checked;
        }
      }

      TextLabel {
        text: 'Name'
        visible: !root.blend.isCamera
      }
      TextField {
        text: blend.name
        placeholderText: 'Untitled Blend'
        visible: !root.blend.isCamera
        Layout.fillWidth: true

        onTextEdited: () => {
          blend.name = text;
        }
      }

      TextLabel {
        text: 'Weight'
        visible: !root.blend.isCamera
      }
      TextField {
        text: { blend.weight.toFixed(2) }
        validator: DoubleValidator {
          bottom: 0
        }
        visible: !root.blend.isCamera
        Layout.fillWidth: true

        onEditingFinished: () => {
          blend.weight = parseFloat(text);
        }
      }

      TextLabel {
        text: 'Coloring method'
      }
      ComboBox {
        Layout.fillWidth: true
        currentIndex: blend.coloringMethod.typeIndex
        model: blend.coloringMethod.types

        onActivated: (index) => {
          blend.coloringMethod.typeIndex = index;
        }
      }

      Item {
        Layout.fillWidth: true
        height: colorLabel.height

        visible: blend.coloringMethod.typeIndex > 0

        TextLabel {
          id: colorLabel
          text: blend.coloringMethod.typeIndex === 1 ? 'Color' : 'Scale'
        }

        Rectangle {
          anchors.top: colorLabel.top
          anchors.bottom: colorLabel.bottom
          anchors.right: parent.right
          // Using the local parameter here for instant updates
          color: projectModel.colorMap.colorAt(root.colorParameter)
          width: height
          visible: blend.coloringMethod.typeIndex === 1
        }
      }
      Slider {
        Layout.fillWidth: true
        value: root.colorParameter
        visible: blend.coloringMethod.typeIndex > 0

        onMoved: () => {
          root.colorParameter = value;
          parameterUpdateDebouncer.restart();
        }
      }
    }
  }
}
