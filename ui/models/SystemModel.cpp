#include "SystemModel.h"
#include <google/protobuf/text_format.h>
#include <QDebug>
#include <QLoggingCategory>
#include <cstdint>
#include <sstream>
#include "core/debug.h"
#include "ui/storage/conversions.h"
#include "ui/storage/defaults.h"

namespace chaoskit::ui {

Q_LOGGING_CATEGORY(systemModelLog, "SystemModel");

SystemModel::SystemModel(ModelFactory* modelFactory, QObject* parent)
    : BaseModel<System>(parent), modelFactory_(modelFactory) {
  setObjectName("system");

  blends_ = new QQmlObjectListModel<BlendModel>(this);
  cameraBlend_ = modelFactory_->createBlendModel(this, /*isCamera=*/true);

  // Listen to proto changes in children and emit protoChanged.
  connect(cameraBlend_, &AbstractBaseModel::protoChanged, this,
          &AbstractBaseModel::protoChanged);
  // Listen to structure changes in children and emit visuallyChanged.
  connect(cameraBlend_, &BlendModel::visuallyChanged, this,
          &SystemModel::visuallyChanged);

  // Debug logging
  connect(this, &SystemModel::minLifetimeChanged, [this]() {
    qCDebug(systemModelLog(), "Min lifetime => %d", minLifetime());
  });
  connect(this, &SystemModel::maxLifetimeChanged, [this]() {
    qCDebug(systemModelLog(), "Max lifetime => %d", maxLifetime());
  });
}

void SystemModel::setProto(System* proto) {
  BaseModel::setProto(proto);

  // Clear old blend models
  for (auto* blend : *blends_) {
    blend->disconnect(this);
  }
  blends_->clear();

  // Create new blend models
  QList<BlendModel*> newModels;
  for (auto& blend : *proto_->mutable_blends()) {
    auto* model = modelFactory_->createBlendModel(blends_);
    model->setProto(&blend);
    connect(model, &AbstractBaseModel::protoChanged, this,
            &AbstractBaseModel::protoChanged);
    connect(model, &BlendModel::visuallyChanged, this,
            &SystemModel::visuallyChanged);
    newModels.append(model);
  }
  blends_->append(newModels);

  // Populate the camera blend
  cameraBlend_->setProto(proto_->mutable_camera());

  const int currentIsolated = isolatedBlendIndex();
  if (currentIsolated != lastIsolatedBlendIndex_) {
    lastIsolatedBlendIndex_ = currentIsolated;
    emit isolatedBlendIndexChanged();
  }

  emit minLifetimeChanged();
  emit maxLifetimeChanged();
  emit isInfiniteLifetimeChanged();
  emit protoChanged();
}

int SystemModel::defaultMaxLifetime() const { return kDefaultMaxLifetime; }

int SystemModel::isolatedBlendIndex() const {
  if (proto_ == nullptr || !proto_->has_isolated_blend()) {
    return -1;
  }
  const uint32_t index = proto_->isolated_blend().index();
  if (index >= static_cast<uint32_t>(proto_->blends_size())) {
    return -1;
  }
  return static_cast<int>(index);
}

void SystemModel::setIsolatedBlendIndex(int index) {
  if (proto_ == nullptr) return;

  if (index == -1) {
    if (!proto_->has_isolated_blend()) return;

    const int previousEffective = isolatedBlendIndex();
    proto_->clear_isolated_blend();
    lastIsolatedBlendIndex_ = -1;
    if (previousEffective != -1) {
      emit isolatedBlendIndexChanged();
    }
    emit protoChanged();
    emit visuallyChanged();
    return;
  }

  if (index < 0 || index >= proto_->blends_size()) return;

  const uint32_t targetIndex = static_cast<uint32_t>(index);
  if (proto_->has_isolated_blend() &&
      proto_->isolated_blend().index() == targetIndex) {
    return;
  }

  proto_->mutable_isolated_blend()->set_index(targetIndex);
  lastIsolatedBlendIndex_ = index;
  emit isolatedBlendIndexChanged();
  emit protoChanged();
  emit visuallyChanged();
}

void SystemModel::toggleIsolatedBlend(int index) {
  if (proto_ == nullptr || index < 0 || index >= proto_->blends_size()) {
    return;
  }
  if (isolatedBlendIndex() == index) {
    clearIsolatedBlend();
  } else {
    setIsolatedBlendIndex(index);
  }
}

void SystemModel::clearIsolatedBlend() { setIsolatedBlendIndex(-1); }

void SystemModel::setMinLifetime(int min) {
  if (min < 0 || min == proto_->min_lifetime()) return;

  // Min lifetime can't be larger than max lifetime unless lifetime is infinite.
  if (!isInfiniteLifetime() && min > proto_->max_lifetime()) return;

  proto_->set_min_lifetime(min);
  emit protoChanged();
  emit visuallyChanged();
  emit minLifetimeChanged();
}

void SystemModel::setMaxLifetime(int max) {
  if (max != core::SystemParticle::INFINITE_LIFETIME && max < 1) return;
  if (max == proto_->max_lifetime()) return;

  auto infiniteChanged =
      (max == core::SystemParticle::INFINITE_LIFETIME) !=
      (proto_->max_lifetime() == core::SystemParticle::INFINITE_LIFETIME);

  // Adjust min lifetime if it would be larger due to this update.
  if (max != core::SystemParticle::INFINITE_LIFETIME &&
      proto_->min_lifetime() > max) {
    proto_->set_min_lifetime(max);
    emit minLifetimeChanged();
  }

  proto_->set_max_lifetime(max);
  emit protoChanged();
  emit visuallyChanged();
  emit maxLifetimeChanged();

  if (infiniteChanged) {
    emit isInfiniteLifetimeChanged();
  }
}

void SystemModel::setInfiniteLifetime(bool infinite) {
  if (infinite == isInfiniteLifetime()) return;

  setMaxLifetime(infinite ? core::SystemParticle::INFINITE_LIFETIME
                          : kDefaultMaxLifetime);
}

void SystemModel::addBlend() {
  if (proto_ == nullptr) return;

  if (proto_->has_isolated_blend() &&
      proto_->isolated_blend().index() >=
          static_cast<uint32_t>(proto_->blends_size())) {
    proto_->clear_isolated_blend();
  }

  auto* model = modelFactory_->createBlendModel(blends_);
  connect(model, &AbstractBaseModel::protoChanged, this,
          &AbstractBaseModel::protoChanged);
  connect(model, &BlendModel::visuallyChanged, this,
          &SystemModel::visuallyChanged);

  Blend* blend = proto_->add_blends();
  initDefaultBlend(blend);
  model->setProto(blend);

  blends_->append(model);
  emit protoChanged();
}

void SystemModel::deleteBlendAt(int index) {
  if (index < 0 || index >= blends_->size()) return;

  const int previousEffective = isolatedBlendIndex();
  const int oldCount = proto_->blends_size();
  if (proto_->has_isolated_blend()) {
    const uint32_t isolated = proto_->isolated_blend().index();
    if (isolated >= static_cast<uint32_t>(oldCount) ||
        isolated == static_cast<uint32_t>(index)) {
      proto_->clear_isolated_blend();
    } else if (static_cast<uint32_t>(index) < isolated) {
      proto_->mutable_isolated_blend()->set_index(isolated - 1);
    }
  }

  blends_->remove(index);
  proto_->mutable_blends()->DeleteSubrange(index, 1);

  const int newEffective = isolatedBlendIndex();
  lastIsolatedBlendIndex_ = newEffective;
  if (newEffective != previousEffective) {
    emit isolatedBlendIndexChanged();
  }
  emit visuallyChanged();
  emit protoChanged();
}

QString SystemModel::astSource() const {
  std::stringstream stream;
  const core::CameraSystem& cameraSystem = toCameraSystem(*proto_);
  stream << cameraSystem;
  return QString::fromStdString(stream.str());
}
QString SystemModel::modelSource() const {
  std::string output;
  if (!google::protobuf::TextFormat::PrintToString(*proto_, &output)) {
    return {};
  }
  return QString::fromStdString(output);
}

}  // namespace chaoskit::ui
