#ifndef CHAOSKIT_UI_CANVASOVERLAYHELPER_H
#define CHAOSKIT_UI_CANVASOVERLAYHELPER_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include "models/ProjectModel.h"

namespace chaoskit::ui {

class CanvasOverlayHelper : public QObject {
  Q_OBJECT
 public:
  explicit CanvasOverlayHelper(ProjectModel* projectModel,
                               QObject* parent = nullptr);

  Q_INVOKABLE [[nodiscard]] QVariantList cameraMatrix() const;
  Q_INVOKABLE [[nodiscard]] QVariantList computeWarpedGrid(
      int blendIndex, int gridN = 12, float range = 1.35f) const;
  Q_INVOKABLE [[nodiscard]] QVariantList computeOrbit(float startX,
                                                      float startY,
                                                      int steps = 26) const;
  Q_INVOKABLE [[nodiscard]] QVariantMap evaluateHealth() const;
  Q_INVOKABLE bool autoFrameCamera();

  Q_INVOKABLE [[nodiscard]] QStringList prototypePresetNames() const;
  Q_INVOKABLE void loadPrototypePreset(const QString& name);

 private:
  ProjectModel* projectModel_;
};

}  // namespace chaoskit::ui

#endif  // CHAOSKIT_UI_CANVASOVERLAYHELPER_H
