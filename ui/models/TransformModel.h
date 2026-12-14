#ifndef CHAOSKIT_UI_MODELS_TRANSFORMMODEL_H
#define CHAOSKIT_UI_MODELS_TRANSFORMMODEL_H

#include <QObject>
#include <QVariantList>
#include "BaseModel.h"
#include "chaoskit.pb.h"

namespace chaoskit::ui {

class TransformModel : public BaseModel<Transform> {
  Q_OBJECT
  Q_PROPERTY(float scaleX READ scaleX WRITE setScaleX NOTIFY scaleXChanged)
  Q_PROPERTY(float scaleY READ scaleY WRITE setScaleY NOTIFY scaleYChanged)
  Q_PROPERTY(
      float rotation READ rotation WRITE setRotation NOTIFY rotationChanged)
  Q_PROPERTY(float shear READ shear WRITE setShear NOTIFY shearChanged)
  Q_PROPERTY(float translationX READ translationX WRITE setTranslationX NOTIFY
                 translationXChanged)
  Q_PROPERTY(float translationY READ translationY WRITE setTranslationY NOTIFY
                 translationYChanged)
  Q_PROPERTY(float determinant READ determinant NOTIFY matrixChanged)
  Q_PROPERTY(QVariantList matrix READ matrix NOTIFY matrixChanged)

 public:
  TransformModel(QObject* parent = nullptr);

  void setProto(Transform* proto) override;

  [[nodiscard]] float scaleX() const { return scaleX_; }
  void setScaleX(float sx);
  [[nodiscard]] float scaleY() const { return scaleY_; }
  void setScaleY(float sy);
  [[nodiscard]] float rotation() const { return rotation_; }
  void setRotation(float angle);
  [[nodiscard]] float shear() const { return shear_; }
  void setShear(float shear);
  [[nodiscard]] float translationX() const { return translationX_; }
  void setTranslationX(float dx);
  [[nodiscard]] float translationY() const { return translationY_; }
  void setTranslationY(float dy);
  [[nodiscard]] float determinant() const;
  [[nodiscard]] QVariantList matrix() const;

  Q_INVOKABLE void setMatrix(float a, float b, float tx, float c, float d,
                             float ty);
  Q_INVOKABLE void reset();
  void resetProto(Transform* proto);

 signals:
  void transformChanged();
  void rotationChanged();
  void scaleXChanged();
  void scaleYChanged();
  void shearChanged();
  void translationXChanged();
  void translationYChanged();
  void matrixChanged();

 private:
  float rotation_ = 0.0f;
  float scaleX_ = 1.0f;
  float scaleY_ = 1.0f;
  float shear_ = 0.0f;
  float translationX_ = 0.0f;
  float translationY_ = 0.0f;

  void decomposeFromProto();
  void updateMatrix();
};

}  // namespace chaoskit::ui

#endif  // CHAOSKIT_UI_MODELS_TRANSFORMMODEL_H
