#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>
#include "ColorMapRegistry.h"
#include "ColoringMethodModel.h"
#include "ModelFactory.h"
#include "ProjectModel.h"
#include "TransformModel.h"
#include "ui/storage/conversions.h"
#include "ui/storage/defaults.h"

namespace chaoskit::ui {
namespace {

using ::testing::IsEmpty;

TEST(ProjectModelTest, ResetProducesCanonicalBlankProjectMatchingAddBlend) {
  ColorMapRegistry registry;
  ModelFactory factory;
  std::unique_ptr<ProjectModel> projectModel(
      factory.createProjectModel(nullptr));
  projectModel->colorMap()->setColorMapRegistry(&registry);

  projectModel->reset();
  SystemModel* system = projectModel->system();
  system->addBlend();
  std::vector<std::string> warnings;
  core::CameraSystem lowered = toCameraSystem(*system->proto(), &warnings);

  EXPECT_FLOAT_EQ(projectModel->gamma(), kDefaultGamma);
  EXPECT_FLOAT_EQ(projectModel->exposure(), kDefaultExposure);
  EXPECT_FLOAT_EQ(projectModel->vibrancy(), kDefaultVibrancy);
  EXPECT_EQ(projectModel->width(), kDefaultWidth);
  EXPECT_EQ(projectModel->height(), kDefaultHeight);
  EXPECT_EQ(projectModel->proto()->color_map().name(), kDefaultColorMapName);
  EXPECT_EQ(projectModel->colorMap()->name(), QStringLiteral("BGR"));
  EXPECT_EQ(system->minLifetime(), kDefaultMinLifetime);
  EXPECT_EQ(system->maxLifetime(), kDefaultMaxLifetime);
  EXPECT_EQ(system->isolatedBlendIndex(), -1);
  ASSERT_EQ(system->blends()->size(), 2);

  BlendModel* initialBlend = system->blends()->at(0);
  BlendModel* addedBlend = system->blends()->at(1);
  EXPECT_EQ(initialBlend->enabled(), addedBlend->enabled());
  EXPECT_FLOAT_EQ(initialBlend->weight(), addedBlend->weight());
  EXPECT_EQ(initialBlend->coloringMethod()->typeIndex(),
            addedBlend->coloringMethod()->typeIndex());
  EXPECT_FLOAT_EQ(initialBlend->coloringMethod()->parameter(),
                  addedBlend->coloringMethod()->parameter());

  EXPECT_TRUE(system->cameraBlend()->isCamera());
  EXPECT_EQ(system->cameraBlend()->name(), QStringLiteral("Camera"));
  EXPECT_TRUE(system->cameraBlend()->enabled());
  EXPECT_THAT(warnings, IsEmpty());
  EXPECT_FALSE(lowered.camera.has_value());
}

TEST(ColoringMethodModelTest, SetTypeIndexAppliesCanonicalDefaultParameters) {
  ColoringMethod proto;
  ColoringMethodModel model(nullptr);
  model.setProto(&proto);

  model.setTypeIndex(1);
  const float singleColorParam = model.parameter();
  model.setTypeIndex(2);
  const float distanceParam = model.parameter();

  EXPECT_FLOAT_EQ(singleColorParam, kDefaultSingleColorParam);
  EXPECT_FLOAT_EQ(distanceParam, kDefaultDistanceParam);
}

TEST(TransformModelTest, ResetClearsNonZeroM12ToExactIdentity) {
  Transform proto;
  proto.set_m11(2.f);
  proto.set_m21(-0.5f);
  proto.set_m31(1.5f);
  proto.set_m12(0.75f);
  proto.set_m22(3.f);
  proto.set_m32(-2.f);
  TransformModel model;
  model.setProto(&proto);

  model.reset();

  EXPECT_FLOAT_EQ(proto.m11(), 1.f);
  EXPECT_FLOAT_EQ(proto.m21(), 0.f);
  EXPECT_FLOAT_EQ(proto.m31(), 0.f);
  EXPECT_FLOAT_EQ(proto.m12(), 0.f);
  EXPECT_FLOAT_EQ(proto.m22(), 1.f);
  EXPECT_FLOAT_EQ(proto.m32(), 0.f);
  EXPECT_FLOAT_EQ(model.scaleX(), 1.f);
  EXPECT_FLOAT_EQ(model.scaleY(), 1.f);
  EXPECT_FLOAT_EQ(model.rotation(), 0.f);
  EXPECT_FLOAT_EQ(model.translationX(), 0.f);
  EXPECT_FLOAT_EQ(model.translationY(), 0.f);
}

TEST(TransformModelTest, ResetProtoClearsNonZeroM12ToExactIdentity) {
  Transform proto;
  proto.set_m11(0.5f);
  proto.set_m21(0.25f);
  proto.set_m31(-1.f);
  proto.set_m12(-0.8f);
  proto.set_m22(0.5f);
  proto.set_m32(2.f);
  TransformModel model;

  model.resetProto(&proto);

  EXPECT_FLOAT_EQ(proto.m11(), 1.f);
  EXPECT_FLOAT_EQ(proto.m21(), 0.f);
  EXPECT_FLOAT_EQ(proto.m31(), 0.f);
  EXPECT_FLOAT_EQ(proto.m12(), 0.f);
  EXPECT_FLOAT_EQ(proto.m22(), 1.f);
  EXPECT_FLOAT_EQ(proto.m32(), 0.f);
}

}  // namespace
}  // namespace chaoskit::ui
