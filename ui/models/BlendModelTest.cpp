#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <QSignalSpy>
#include <memory>
#include <string>
#include "BlendModel.h"
#include "ModelFactory.h"
#include "SystemModel.h"
#include "ui/storage/defaults.h"

namespace chaoskit::ui {
namespace {

class BlendModelTest : public ::testing::Test {
 protected:
  void SetUp() override {
    systemProto_ = std::make_unique<System>();
    initDefaultBlend(systemProto_->add_blends());

    systemModel_ = std::make_unique<SystemModel>(&factory_);
    systemModel_->setProto(systemProto_.get());
  }

  ModelFactory factory_;
  std::unique_ptr<System> systemProto_;
  std::unique_ptr<SystemModel> systemModel_;
};

TEST_F(BlendModelTest, CameraBlendExposesFixedCameraInvariants) {
  auto loadedSystem = std::make_unique<System>();
  loadedSystem->mutable_camera()->set_enabled(false);
  loadedSystem->mutable_camera()->set_name("CustomCamera");
  loadedSystem->mutable_camera()->set_weight(3.5f);

  systemModel_->setProto(loadedSystem.get());
  BlendModel* camera = systemModel_->cameraBlend();

  EXPECT_TRUE(camera->isCamera());
  EXPECT_EQ(camera->name(), QStringLiteral("Camera"));
  EXPECT_TRUE(camera->enabled());
  EXPECT_EQ(loadedSystem->camera().name(), "CustomCamera");
  EXPECT_FALSE(loadedSystem->camera().enabled());
}

TEST_F(BlendModelTest, CameraBlendIgnoresNameWeightAndEnabledMutations) {
  BlendModel* camera = systemModel_->cameraBlend();
  QSignalSpy nameSpy(camera, &BlendModel::nameChanged);
  QSignalSpy weightSpy(camera, &BlendModel::weightChanged);
  QSignalSpy enabledSpy(camera, &BlendModel::enabledChanged);
  QSignalSpy protoSpy(camera, &AbstractBaseModel::protoChanged);
  QSignalSpy visualSpy(camera, &BlendModel::visuallyChanged);
  const bool initialProtoEnabled = systemProto_->camera().enabled();
  const float initialProtoWeight = systemProto_->camera().weight();
  const std::string initialProtoName = systemProto_->camera().name();

  camera->setName(QStringLiteral("Renamed"));
  camera->setWeight(4.2f);
  camera->setEnabled(false);
  camera->setEnabled(true);

  EXPECT_EQ(camera->name(), QStringLiteral("Camera"));
  EXPECT_TRUE(camera->enabled());
  EXPECT_EQ(systemProto_->camera().name(), initialProtoName);
  EXPECT_FLOAT_EQ(systemProto_->camera().weight(), initialProtoWeight);
  EXPECT_EQ(systemProto_->camera().enabled(), initialProtoEnabled);
  EXPECT_EQ(nameSpy.size(), 0);
  EXPECT_EQ(weightSpy.size(), 0);
  EXPECT_EQ(enabledSpy.size(), 0);
  EXPECT_EQ(protoSpy.size(), 0);
  EXPECT_EQ(visualSpy.size(), 0);
}

TEST_F(BlendModelTest, RegularBlendAllowsNameWeightAndEnabledMutations) {
  BlendModel* blend = systemModel_->blends()->at(0);
  QSignalSpy nameSpy(blend, &BlendModel::nameChanged);
  QSignalSpy weightSpy(blend, &BlendModel::weightChanged);
  QSignalSpy enabledSpy(blend, &BlendModel::enabledChanged);

  blend->setName(QStringLiteral("Swirl Branch"));
  blend->setWeight(2.5f);
  blend->setEnabled(false);

  EXPECT_FALSE(blend->isCamera());
  EXPECT_EQ(blend->name(), QStringLiteral("Swirl Branch"));
  EXPECT_FLOAT_EQ(blend->weight(), 2.5f);
  EXPECT_FALSE(blend->enabled());
  EXPECT_EQ(nameSpy.size(), 1);
  EXPECT_EQ(weightSpy.size(), 1);
  EXPECT_EQ(enabledSpy.size(), 1);
}

TEST_F(BlendModelTest, AddFormulaSetsUnitXYWeights) {
  BlendModel* blend = systemModel_->blends()->at(0);

  blend->addFormula(QStringLiteral("DeJong"));
  ASSERT_EQ(blend->formulas()->size(), 1);
  const Formula& protoFormula = blend->proto()->formulas(0);

  EXPECT_EQ(protoFormula.type(), "DeJong");
  EXPECT_FLOAT_EQ(protoFormula.weight().x(), 1.f);
  EXPECT_FLOAT_EQ(protoFormula.weight().y(), 1.f);
  EXPECT_FLOAT_EQ(blend->formulas()->at(0)->weight(), 1.f);
}

TEST_F(BlendModelTest, AddPreAndAddPostInitializeExactIdentityTransforms) {
  BlendModel* blend = systemModel_->blends()->at(0);

  blend->addPre();
  blend->addPost();
  ASSERT_NE(blend->pre(), nullptr);
  ASSERT_NE(blend->post(), nullptr);

  const Transform& pre = blend->proto()->pre();
  const Transform& post = blend->proto()->post();
  EXPECT_FLOAT_EQ(pre.m11(), 1.f);
  EXPECT_FLOAT_EQ(pre.m21(), 0.f);
  EXPECT_FLOAT_EQ(pre.m31(), 0.f);
  EXPECT_FLOAT_EQ(pre.m12(), 0.f);
  EXPECT_FLOAT_EQ(pre.m22(), 1.f);
  EXPECT_FLOAT_EQ(pre.m32(), 0.f);
  EXPECT_FLOAT_EQ(post.m11(), 1.f);
  EXPECT_FLOAT_EQ(post.m21(), 0.f);
  EXPECT_FLOAT_EQ(post.m31(), 0.f);
  EXPECT_FLOAT_EQ(post.m12(), 0.f);
  EXPECT_FLOAT_EQ(post.m22(), 1.f);
  EXPECT_FLOAT_EQ(post.m32(), 0.f);
}

}  // namespace
}  // namespace chaoskit::ui
