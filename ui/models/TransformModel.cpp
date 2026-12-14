#include "TransformModel.h"

#include <cmath>

namespace chaoskit::ui {

TransformModel::TransformModel(QObject *parent) : BaseModel<Transform>(parent) {
  setObjectName("transform");

  // Emit changed signals on all properties when transformChanged emits.
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::scaleXChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::scaleYChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::rotationChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::shearChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::translationXChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::translationYChanged);
  connect(this, &TransformModel::transformChanged, this,
          &TransformModel::matrixChanged);
}

void TransformModel::setProto(Transform *proto) {
  BaseModel::setProto(proto);
  decomposeFromProto();
  emit transformChanged();
  emit protoChanged();
}

void TransformModel::decomposeFromProto() {
  if (proto_ == nullptr) {
    rotation_ = 0.0f;
    scaleX_ = 1.0f;
    scaleY_ = 1.0f;
    shear_ = 0.0f;
    translationX_ = 0.0f;
    translationY_ = 0.0f;
    return;
  }

  // Convert the matrix stored in the proto ([m11, m21, m31, m12, m22, m32]) to
  // SRS + shear parameters.
  translationX_ = proto_->m31();
  translationY_ = proto_->m32();
  const float a = proto_->m11();
  const float b = proto_->m21();
  const float c = proto_->m12();
  const float d = proto_->m22();

  scaleX_ = std::hypot(a, c);
  constexpr float kPi = 3.14159265358979323846f;
  const float rotRad = std::atan2(c, a);
  rotation_ = rotRad * 180.0f / kPi;

  const float ux = scaleX_ > 1e-6f ? (a / scaleX_) : 1.0f;
  const float uy = scaleX_ > 1e-6f ? (c / scaleX_) : 0.0f;
  const float shearProj = b * ux + d * uy;
  scaleY_ = -b * uy + d * ux;
  shear_ = std::abs(scaleY_) > 1e-6f ? (shearProj / scaleY_) : 0.0f;
}

void TransformModel::setScaleX(float sx) {
  if (qFuzzyCompare(scaleX_, sx)) return;
  scaleX_ = sx;
  updateMatrix();
  emit scaleXChanged();
}

void TransformModel::setScaleY(float sy) {
  if (qFuzzyCompare(scaleY_, sy)) return;
  scaleY_ = sy;
  updateMatrix();
  emit scaleYChanged();
}

void TransformModel::setRotation(float angle) {
  if (qFuzzyCompare(rotation_, angle)) return;
  rotation_ = angle;
  updateMatrix();
  emit rotationChanged();
}

void TransformModel::setShear(float shear) {
  if (qFuzzyCompare(shear_, shear)) return;
  shear_ = shear;
  updateMatrix();
  emit shearChanged();
}

void TransformModel::setTranslationX(float dx) {
  if (qFuzzyCompare(translationX_, dx)) return;
  translationX_ = dx;
  updateMatrix();
  emit translationXChanged();
}

void TransformModel::setTranslationY(float dy) {
  if (qFuzzyCompare(translationY_, dy)) return;
  translationY_ = dy;
  updateMatrix();
  emit translationYChanged();
}

float TransformModel::determinant() const {
  if (proto_ == nullptr) return 1.0f;
  return proto_->m11() * proto_->m22() - proto_->m21() * proto_->m12();
}

QVariantList TransformModel::matrix() const {
  if (proto_ == nullptr) {
    return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  }
  return {proto_->m11(), proto_->m21(), proto_->m31(),
          proto_->m12(), proto_->m22(), proto_->m32()};
}

void TransformModel::setMatrix(float a, float b, float tx, float c, float d,
                               float ty) {
  if (proto_ == nullptr) return;
  proto_->set_m11(a);
  proto_->set_m21(b);
  proto_->set_m31(tx);
  proto_->set_m12(c);
  proto_->set_m22(d);
  proto_->set_m32(ty);
  decomposeFromProto();
  emit transformChanged();
  emit protoChanged();
}

void TransformModel::reset() {
  if (proto_ == nullptr) return;
  proto_->set_m11(1.0f);
  proto_->set_m21(0.0f);
  proto_->set_m31(0.0f);
  proto_->set_m12(0.0f);
  proto_->set_m22(1.0f);
  proto_->set_m32(0.0f);

  // Trigger an update of all properties.
  setProto(proto_);
}

void TransformModel::resetProto(Transform *proto) {
  // Set all fields to defaults.
  proto->set_m11(1.0f);
  proto->set_m21(0.0f);
  proto->set_m31(0.0f);
  proto->set_m12(0.0f);
  proto->set_m22(1.0f);
  proto->set_m32(0.0f);

  // Set the proto.
  setProto(proto);
}

void TransformModel::updateMatrix() {
  if (proto_ == nullptr) return;
  constexpr float kPi = 3.14159265358979323846f;
  const float rad = rotation_ * kPi / 180.0f;
  const float cs = std::cos(rad);
  const float sn = std::sin(rad);
  proto_->set_m11(cs * scaleX_);
  proto_->set_m12(sn * scaleX_);
  proto_->set_m21((cs * shear_ - sn) * scaleY_);
  proto_->set_m22((sn * shear_ + cs) * scaleY_);
  proto_->set_m31(translationX_);
  proto_->set_m32(translationY_);
  emit matrixChanged();
  emit protoChanged();
}

}  // namespace chaoskit::ui
