#include "defaults.h"

#include <memory>
#include <string>
#include <string_view>

namespace chaoskit::ui {

namespace {

constexpr float kStartupCameraScaleX = 0.5f;
constexpr float kStartupCameraScaleY = 1.f;
constexpr float kStartupCameraTranslateX = 0.5f;
constexpr float kStartupCameraTranslateY = 0.5f;

void initProjectDefaults(Project* project) {
  project->set_gamma(kDefaultGamma);
  project->set_exposure(kDefaultExposure);
  project->set_vibrancy(kDefaultVibrancy);
  project->set_width(kDefaultWidth);
  project->set_height(kDefaultHeight);
  project->mutable_color_map()->set_name(std::string(kDefaultColorMapName));

  System* system = project->mutable_system();
  system->set_min_lifetime(kDefaultMinLifetime);
  system->set_max_lifetime(kDefaultMaxLifetime);
}

}  // namespace

std::unique_ptr<Project> createStartupProject() {
  auto project = std::make_unique<Project>();
  initProjectDefaults(project.get());

  System* system = project->mutable_system();
  Blend* blend = system->add_blends();
  initDefaultBlend(blend);
  blend->mutable_coloring_method()->set_distance(0.2f);

  Formula* formula = blend->add_formulas();
  initDefaultFormula(formula, "DeJong");
  formula->add_params(9.379666578024626e-01f);
  formula->add_params(1.938709271140397e+00f);
  formula->add_params(-1.580897020176053e-01f);
  formula->add_params(-1.430070123635232e+00f);

  // Equivalent to scaling by (0.5, 1.0) after translating by (0.5, 0.5)
  // (QTransform::fromScale(0.5, 1.0).translate(0.5, 0.5)).
  Transform* cameraPost = system->mutable_camera()->mutable_post();
  initIdentityTransform(cameraPost);
  cameraPost->set_m11(kStartupCameraScaleX);
  cameraPost->set_m22(kStartupCameraScaleY);
  cameraPost->set_m31(kStartupCameraTranslateX * kStartupCameraScaleX);
  cameraPost->set_m32(kStartupCameraTranslateY * kStartupCameraScaleY);

  return project;
}

std::unique_ptr<Project> createBlankProject() {
  auto project = std::make_unique<Project>();
  initProjectDefaults(project.get());

  initDefaultBlend(project->mutable_system()->add_blends());

  return project;
}

void initDefaultBlend(Blend* blend) {
  if (blend == nullptr) return;

  blend->set_enabled(true);
  blend->set_weight(1.f);
  blend->mutable_coloring_method()->set_single_color(kDefaultSingleColorParam);
}

void initDefaultFormula(Formula* formula, std::string_view type) {
  if (formula == nullptr) return;

  formula->set_type(std::string(type));
  Formula::Weight* weight = formula->mutable_weight();
  weight->set_x(1.f);
  weight->set_y(1.f);
}

void initIdentityTransform(Transform* transform) {
  if (transform == nullptr) return;

  transform->set_m11(1.f);
  transform->set_m21(0.f);
  transform->set_m31(0.f);
  transform->set_m12(0.f);
  transform->set_m22(1.f);
  transform->set_m32(0.f);
}

}  // namespace chaoskit::ui
