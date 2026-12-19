#ifndef CHAOSKIT_UI_STORAGE_DEFAULTS_H
#define CHAOSKIT_UI_STORAGE_DEFAULTS_H

#include <chaoskit.pb.h>
#include <cstdint>
#include <memory>
#include <string_view>

namespace chaoskit::ui {

inline constexpr std::string_view kDefaultColorMapName = "BGR";
inline constexpr int32_t kDefaultMinLifetime = 0;
inline constexpr int32_t kDefaultMaxLifetime = 30;
inline constexpr float kDefaultSingleColorParam = 0.5f;
inline constexpr float kDefaultDistanceParam = 0.1f;
inline constexpr float kDefaultGamma = 2.2f;
inline constexpr float kDefaultExposure = 0.f;
inline constexpr float kDefaultVibrancy = 0.f;
inline constexpr uint32_t kDefaultWidth = 1024;
inline constexpr uint32_t kDefaultHeight = 1024;

std::unique_ptr<Project> createStartupProject();
std::unique_ptr<Project> createBlankProject();

void initDefaultBlend(Blend* blend);
void initDefaultFormula(Formula* formula, std::string_view type);
void initIdentityTransform(Transform* transform);

}  // namespace chaoskit::ui

#endif  // CHAOSKIT_UI_STORAGE_DEFAULTS_H
