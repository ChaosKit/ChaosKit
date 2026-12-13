import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ChaosKit

ColumnLayout {
  id: root

  property QtObject systemView: null

  spacing: Theme.padding

  ImageSizeEditor {
    objectName: "imageSizeEditor"
  }
  ToneMappingEditor {
    objectName: "toneMappingEditor"
  }
  ColorMapEditor {
    objectName: "colorMapEditor"
  }
  AccumulationEditor {
    objectName: "accumulationEditor"
    systemView: root.systemView

    Layout.fillWidth: true
  }
}
