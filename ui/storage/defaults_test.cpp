#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

#include "conversions.h"
#include "defaults.h"

namespace chaoskit::ui {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

TEST(DefaultsTest, CreateStartupProjectProducesExpectedDeJongShowcase) {
  std::unique_ptr<Project> project = createStartupProject();

  ASSERT_NE(project, nullptr);
  EXPECT_FLOAT_EQ(project->gamma(), kDefaultGamma);
  EXPECT_FLOAT_EQ(project->exposure(), kDefaultExposure);
  EXPECT_FLOAT_EQ(project->vibrancy(), kDefaultVibrancy);
  EXPECT_EQ(project->width(), kDefaultWidth);
  EXPECT_EQ(project->height(), kDefaultHeight);
  EXPECT_EQ(project->color_map().name(), kDefaultColorMapName);

  const System& system = project->system();
  EXPECT_EQ(system.min_lifetime(), kDefaultMinLifetime);
  EXPECT_EQ(system.max_lifetime(), kDefaultMaxLifetime);
  ASSERT_EQ(system.blends_size(), 1);

  const Blend& blend = system.blends(0);
  EXPECT_TRUE(blend.enabled());
  EXPECT_FLOAT_EQ(blend.weight(), 1.f);
  EXPECT_EQ(blend.coloring_method().method_case(), ColoringMethod::kDistance);
  EXPECT_FLOAT_EQ(blend.coloring_method().distance(), 0.2f);
  ASSERT_EQ(blend.formulas_size(), 1);

  const Formula& formula = blend.formulas(0);
  EXPECT_EQ(formula.type(), "DeJong");
  EXPECT_FLOAT_EQ(formula.weight().x(), 1.f);
  EXPECT_FLOAT_EQ(formula.weight().y(), 1.f);
  EXPECT_EQ(formula.params_size(), 4);

  ASSERT_TRUE(system.has_camera());
  ASSERT_TRUE(system.camera().has_post());
  const Transform& cameraPost = system.camera().post();
  EXPECT_FLOAT_EQ(cameraPost.m11(), 0.5f);
  EXPECT_FLOAT_EQ(cameraPost.m21(), 0.f);
  EXPECT_FLOAT_EQ(cameraPost.m31(), 0.25f);
  EXPECT_FLOAT_EQ(cameraPost.m12(), 0.f);
  EXPECT_FLOAT_EQ(cameraPost.m22(), 1.f);
  EXPECT_FLOAT_EQ(cameraPost.m32(), 0.5f);
}

TEST(DefaultsTest, CreateStartupProjectLowersWithZeroWarningsAndActiveCamera) {
  std::unique_ptr<Project> project = createStartupProject();
  std::vector<std::string> warnings;

  core::CameraSystem cameraSystem =
      toCameraSystem(project->system(), &warnings);

  EXPECT_THAT(warnings, IsEmpty());
  EXPECT_EQ(cameraSystem.lifetime,
            core::Lifetime(kDefaultMinLifetime, kDefaultMaxLifetime));
  ASSERT_TRUE(cameraSystem.camera.has_value());
  EXPECT_THAT(cameraSystem.camera->params.at(core::TransformIndex{0}),
              ElementsAre(0.5f, 0.f, 0.25f, 0.f, 1.f, 0.5f));
}

TEST(DefaultsTest, CreateBlankProjectProducesCanonicalDefaultsAndEmptyCamera) {
  std::unique_ptr<Project> project = createBlankProject();

  ASSERT_NE(project, nullptr);
  EXPECT_FLOAT_EQ(project->gamma(), kDefaultGamma);
  EXPECT_FLOAT_EQ(project->exposure(), kDefaultExposure);
  EXPECT_FLOAT_EQ(project->vibrancy(), kDefaultVibrancy);
  EXPECT_EQ(project->width(), kDefaultWidth);
  EXPECT_EQ(project->height(), kDefaultHeight);
  EXPECT_EQ(project->color_map().name(), kDefaultColorMapName);

  const System& system = project->system();
  EXPECT_EQ(system.min_lifetime(), kDefaultMinLifetime);
  EXPECT_EQ(system.max_lifetime(), kDefaultMaxLifetime);
  EXPECT_FALSE(system.has_camera());
  ASSERT_EQ(system.blends_size(), 1);

  const Blend& blend = system.blends(0);
  EXPECT_TRUE(blend.enabled());
  EXPECT_FLOAT_EQ(blend.weight(), 1.f);
  EXPECT_EQ(blend.coloring_method().method_case(),
            ColoringMethod::kSingleColor);
  EXPECT_FLOAT_EQ(blend.coloring_method().single_color(),
                  kDefaultSingleColorParam);
}

TEST(DefaultsTest, CreateBlankProjectLowersWithZeroWarningsAndNoCamera) {
  std::unique_ptr<Project> project = createBlankProject();
  std::vector<std::string> warnings;

  core::CameraSystem cameraSystem =
      toCameraSystem(project->system(), &warnings);

  EXPECT_THAT(warnings, IsEmpty());
  EXPECT_EQ(cameraSystem.lifetime,
            core::Lifetime(kDefaultMinLifetime, kDefaultMaxLifetime));
  EXPECT_FALSE(cameraSystem.camera.has_value());
}

TEST(DefaultsTest, InitDefaultBlendSetsEnabledWeightAndSingleColor) {
  Blend blend;

  initDefaultBlend(&blend);

  EXPECT_TRUE(blend.enabled());
  EXPECT_FLOAT_EQ(blend.weight(), 1.f);
  EXPECT_EQ(blend.coloring_method().method_case(),
            ColoringMethod::kSingleColor);
  EXPECT_FLOAT_EQ(blend.coloring_method().single_color(),
                  kDefaultSingleColorParam);
}

TEST(DefaultsTest, InitDefaultFormulaSetsTypeAndUnitWeights) {
  Formula formula;

  initDefaultFormula(&formula, "Swirl");

  EXPECT_EQ(formula.type(), "Swirl");
  EXPECT_FLOAT_EQ(formula.weight().x(), 1.f);
  EXPECT_FLOAT_EQ(formula.weight().y(), 1.f);
  EXPECT_EQ(formula.params_size(), 0);
}

TEST(DefaultsTest, InitIdentityTransformClearsAllSixCoefficientsIncludingM12) {
  Transform transform;
  transform.set_m11(2.f);
  transform.set_m21(-3.f);
  transform.set_m31(4.f);
  transform.set_m12(5.f);
  transform.set_m22(-6.f);
  transform.set_m32(7.f);

  initIdentityTransform(&transform);

  EXPECT_FLOAT_EQ(transform.m11(), 1.f);
  EXPECT_FLOAT_EQ(transform.m21(), 0.f);
  EXPECT_FLOAT_EQ(transform.m31(), 0.f);
  EXPECT_FLOAT_EQ(transform.m12(), 0.f);
  EXPECT_FLOAT_EQ(transform.m22(), 1.f);
  EXPECT_FLOAT_EQ(transform.m32(), 0.f);
}

}  // namespace
}  // namespace chaoskit::ui
