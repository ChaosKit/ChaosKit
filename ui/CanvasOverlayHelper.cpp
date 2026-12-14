#include "CanvasOverlayHelper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "chaoskit.pb.h"
#include "core/CameraSystem.h"
#include "core/CameraSystemProcessor.h"
#include "core/Rng.h"
#include "core/SystemParticle.h"
#include "core/SystemProcessor.h"
#include "ui/models/BlendModel.h"
#include "ui/models/SystemModel.h"
#include "ui/models/TransformModel.h"
#include "ui/storage/conversions.h"

namespace chaoskit::ui {

namespace {

class ConstantRng final : public core::Rng {
 public:
  double randomDouble(double min, double max) override {
    return min + 0.75 * (max - min);
  }
  float randomFloat(float min, float max) override {
    return min + 0.75f * (max - min);
  }
  int randomInt(int min, int /*max*/) override { return min; }
};

class SeededRng final : public core::Rng {
 public:
  explicit SeededRng(uint32_t seed) : state_(seed) {}

  double randomDouble(double min, double max) override {
    return min + next01() * (max - min);
  }
  float randomFloat(float min, float max) override {
    return min + static_cast<float>(next01()) * (max - min);
  }
  int randomInt(int min, int max) override {
    if (max <= min) return min;
    const uint32_t span = static_cast<uint32_t>(max - min + 1);
    return min + static_cast<int>(nextU32() % span);
  }

 private:
  uint32_t nextU32() {
    state_ = state_ * 1664525u + 1013904223u;
    return state_;
  }
  double next01() { return static_cast<double>(nextU32()) / 4294967296.0; }

  uint32_t state_;
};

std::array<float, 6> transformToArray(const Transform& t) {
  return {t.m11(), t.m21(), t.m31(), t.m12(), t.m22(), t.m32()};
}

std::array<float, 6> multiplyAffine(const std::array<float, 6>& lhs,
                                    const std::array<float, 6>& rhs) {
  return {
      lhs[0] * rhs[0] + lhs[1] * rhs[3],
      lhs[0] * rhs[1] + lhs[1] * rhs[4],
      lhs[0] * rhs[2] + lhs[1] * rhs[5] + lhs[2],
      lhs[3] * rhs[0] + lhs[4] * rhs[3],
      lhs[3] * rhs[1] + lhs[4] * rhs[4],
      lhs[3] * rhs[2] + lhs[4] * rhs[5] + lhs[5],
  };
}

std::array<float, 6> matFromSrs(float tx, float ty, float sx, float sy,
                                float deg) {
  constexpr float kPi = 3.14159265358979323846f;
  const float rad = deg * kPi / 180.0f;
  const float cs = std::cos(rad);
  const float sn = std::sin(rad);
  return {cs * sx, -sn * sy, tx, sn * sx, cs * sy, ty};
}

void setProtoTransform(Transform* proto, const std::array<float, 6>& m) {
  proto->set_m11(m[0]);
  proto->set_m21(m[1]);
  proto->set_m31(m[2]);
  proto->set_m12(m[3]);
  proto->set_m22(m[4]);
  proto->set_m32(m[5]);
}

void addFormula(Blend* blend, const char* type, float weight,
                const std::vector<float>& params = {}) {
  auto* f = blend->add_formulas();
  f->set_type(type);
  f->mutable_weight()->set_x(weight);
  for (float p : params) {
    f->add_params(p);
  }
}

std::unique_ptr<Project> createBaseProject(const char* colorMapName,
                                           int minLifetime, int maxLifetime) {
  auto project = std::make_unique<Project>();
  project->set_gamma(2.2f);
  project->set_exposure(0.f);
  project->set_vibrancy(0.f);
  project->set_width(1024);
  project->set_height(1024);
  project->mutable_color_map()->set_name(colorMapName);

  auto* system = project->mutable_system();
  system->set_min_lifetime(minLifetime);
  system->set_max_lifetime(maxLifetime);
  system->mutable_camera()->set_enabled(true);
  return project;
}

}  // namespace

CanvasOverlayHelper::CanvasOverlayHelper(ProjectModel* projectModel,
                                         QObject* parent)
    : QObject(parent), projectModel_(projectModel) {}

QVariantList CanvasOverlayHelper::cameraMatrix() const {
  if (projectModel_ == nullptr || projectModel_->proto() == nullptr) {
    return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  }
  const auto& camera = projectModel_->proto()->system().camera();
  if (!camera.enabled()) {
    return {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  }

  constexpr std::array<float, 6> kIdentity{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  const std::array<float, 6> pre =
      camera.has_pre() ? transformToArray(camera.pre()) : kIdentity;
  const std::array<float, 6> post =
      camera.has_post() ? transformToArray(camera.post()) : kIdentity;
  const auto combined = multiplyAffine(post, pre);
  return {combined[0], combined[1], combined[2],
          combined[3], combined[4], combined[5]};
}

QVariantList CanvasOverlayHelper::computeWarpedGrid(int blendIndex, int gridN,
                                                    float range) const {
  QVariantList out;
  if (projectModel_ == nullptr || projectModel_->proto() == nullptr ||
      gridN <= 0) {
    return out;
  }

  const System& system = projectModel_->proto()->system();
  if (blendIndex < 0 || blendIndex >= system.blends_size()) {
    return out;
  }

  auto rng = std::make_shared<ConstantRng>();
  core::SystemProcessor blendProc(toTransformSystem(system.blends(blendIndex)),
                                  rng);
  blendProc.setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);

  std::unique_ptr<core::SystemProcessor> camProc;
  if (system.has_camera() && system.camera().enabled()) {
    camProc = std::make_unique<core::SystemProcessor>(
        toTransformSystem(system.camera()), rng);
    camProc->setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);
  }

  const int count = (gridN + 1) * (gridN + 1);
  out.reserve(count * 3);

  for (int iy = 0; iy <= gridN; ++iy) {
    const float gy = -range + (2.0f * range * static_cast<float>(iy)) /
                                  static_cast<float>(gridN);
    for (int ix = 0; ix <= gridN; ++ix) {
      const float gx = -range + (2.0f * range * static_cast<float>(ix)) /
                                    static_cast<float>(gridN);
      core::SystemParticle p(gx, gy, 0.0f,
                             core::SystemParticle::INFINITE_LIFETIME);
      p = blendProc.process(p);
      bool ok = std::isfinite(p.x()) && std::isfinite(p.y()) &&
                std::abs(p.x()) < 1e4f && std::abs(p.y()) < 1e4f;
      if (ok && camProc) {
        p = camProc->process(p);
        ok = std::isfinite(p.x()) && std::isfinite(p.y()) &&
             std::abs(p.x()) < 1e4f && std::abs(p.y()) < 1e4f;
      }
      out.append(ok ? p.x() : 0.0f);
      out.append(ok ? p.y() : 0.0f);
      out.append(ok ? 1 : 0);
    }
  }
  return out;
}

QVariantList CanvasOverlayHelper::computeOrbit(float startX, float startY,
                                               int steps) const {
  QVariantList out;
  if (projectModel_ == nullptr || projectModel_->proto() == nullptr) {
    return out;
  }

  const System& system = projectModel_->proto()->system();
  if (system.blends_size() == 0) {
    return out;
  }

  struct ActiveEntry {
    int index;
    double cumWeight;
    core::SystemProcessor proc;
  };

  auto rng = std::make_shared<SeededRng>(133742u);
  std::vector<ActiveEntry> active;
  double totalWeight = 0.0;

  if (system.has_isolated_blend() &&
      static_cast<int>(system.isolated_blend().index()) <
          system.blends_size()) {
    const int idx = static_cast<int>(system.isolated_blend().index());
    totalWeight = 1.0;
    core::SystemProcessor proc(toTransformSystem(system.blends(idx)), rng);
    proc.setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);
    active.push_back({idx, totalWeight, std::move(proc)});
  } else {
    for (int i = 0; i < system.blends_size(); ++i) {
      const Blend& b = system.blends(i);
      if (!b.enabled() || b.weight() <= 0.0f) continue;
      totalWeight += static_cast<double>(b.weight());
      core::SystemProcessor proc(toTransformSystem(b), rng);
      proc.setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);
      active.push_back({i, totalWeight, std::move(proc)});
    }
    if (active.empty()) {
      totalWeight = 1.0;
      core::SystemProcessor proc(toTransformSystem(system.blends(0)), rng);
      proc.setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);
      active.push_back({0, totalWeight, std::move(proc)});
    }
  }

  std::unique_ptr<core::SystemProcessor> camProc;
  if (system.has_camera() && system.camera().enabled()) {
    camProc = std::make_unique<core::SystemProcessor>(
        toTransformSystem(system.camera()), rng);
    camProc->setLifetimeRange(0, core::SystemParticle::INFINITE_LIFETIME);
  }

  auto mapCamera = [&camProc](core::SystemParticle p) {
    return camProc ? camProc->process(p) : p;
  };

  core::SystemParticle p(startX, startY, 0.5f,
                         core::SystemParticle::INFINITE_LIFETIME);
  const core::SystemParticle p0Cam = mapCamera(p);
  if (!std::isfinite(p0Cam.x()) || !std::isfinite(p0Cam.y())) {
    return out;
  }

  out.reserve((steps + 1) * 3);
  out.append(p0Cam.x());
  out.append(p0Cam.y());
  out.append(-1);

  for (int step = 0; step < steps; ++step) {
    const double r = rng->randomDouble(0.0, totalWeight);
    ActiveEntry* chosen = &active.back();
    for (size_t i = 0; i < active.size(); ++i) {
      if (r <= active[i].cumWeight) {
        chosen = &active[i];
        break;
      }
    }
    p = chosen->proc.process(p);
    if (!std::isfinite(p.x()) || !std::isfinite(p.y()) ||
        std::abs(p.x()) > 100.0f || std::abs(p.y()) > 100.0f) {
      break;
    }
    const core::SystemParticle camP = mapCamera(p);
    if (!std::isfinite(camP.x()) || !std::isfinite(camP.y())) {
      break;
    }
    out.append(camP.x());
    out.append(camP.y());
    out.append(chosen->index);
  }

  return out;
}

QVariantMap CanvasOverlayHelper::evaluateHealth() const {
  QVariantMap result;
  if (projectModel_ == nullptr || projectModel_->proto() == nullptr) {
    result.insert(QStringLiteral("status"), QStringLiteral("empty"));
    result.insert(QStringLiteral("message"), QStringLiteral("No project"));
    return result;
  }

  const Project* project = projectModel_->proto();
  const System& system = project->system();
  if (system.blends_size() == 0) {
    result.insert(QStringLiteral("status"), QStringLiteral("empty"));
    result.insert(QStringLiteral("message"),
                  QStringLiteral("No active blends"));
    return result;
  }

  auto rng = std::make_shared<SeededRng>(424242u);
  const core::CameraSystem cameraSystem = toCameraSystem(system);
  core::CameraSystemProcessor processor(cameraSystem, rng);
  core::SystemParticle particle = processor.createParticle();

  const float width = static_cast<float>((std::max)(1u, project->width()));
  const float height = static_cast<float>((std::max)(1u, project->height()));
  const float halfMax = 0.5f * (std::max)(width, height);
  const float halfWidth = 0.5f * width;
  const float halfHeight = 0.5f * height;

  constexpr int kGridRes = 128;
  std::vector<uint8_t> cells(kGridRes * kGridRes, 0);
  int uniqueCells = 0;
  int plotted = 0;
  int inView = 0;
  int escaped = 0;

  constexpr int kTotalTicks = 2500;
  for (int i = 0; i < kTotalTicks; ++i) {
    if (!processor.step(particle)) {
      if (particle.lifetime == 0 && particle.warmup == 0) {
        ++escaped;
      }
      continue;
    }
    if (std::abs(particle.x()) > 1e4f || std::abs(particle.y()) > 1e4f) {
      ++escaped;
      particle.lifetime = 0;
      continue;
    }

    const core::SystemParticle out = processor.processCamera(particle);
    if (!std::isfinite(out.x()) || !std::isfinite(out.y())) {
      ++escaped;
      particle.lifetime = 0;
      continue;
    }

    ++plotted;
    const float fx = out.x() * halfMax + halfWidth;
    const float fy = out.y() * halfMax + halfHeight;
    if (fx >= 0.0f && fy >= 0.0f && fx < width && fy < height) {
      ++inView;
      const int gx = std::clamp(static_cast<int>((fx / width) * kGridRes), 0,
                                kGridRes - 1);
      const int gy = std::clamp(static_cast<int>((fy / height) * kGridRes), 0,
                                kGridRes - 1);
      const size_t idx =
          static_cast<size_t>(gy) * kGridRes + static_cast<size_t>(gx);
      if (cells[idx] == 0) {
        cells[idx] = 1;
        ++uniqueCells;
      }
    }
  }

  const double escapeRate =
      static_cast<double>(escaped) / static_cast<double>(plotted + escaped + 1);
  const double hitRate =
      static_cast<double>(inView) / static_cast<double>(plotted + 1);

  QString status = QStringLiteral("healthy");
  QString message = QStringLiteral("Healthy");
  if (plotted == 0 && escaped == 0) {
    status = QStringLiteral("empty");
    message = QStringLiteral("No active blends");
  } else if (escapeRate > 0.65) {
    status = QStringLiteral("escaping");
    message = QStringLiteral("Escaping (scale down)");
  } else if (hitRate < 0.08) {
    status = QStringLiteral("offscreen");
    message = QStringLiteral("Off-screen");
  } else if (uniqueCells < 40) {
    status = QStringLiteral("collapsed");
    message = QStringLiteral("Collapsed (%1 cells)").arg(uniqueCells);
  }

  result.insert(QStringLiteral("status"), status);
  result.insert(QStringLiteral("message"), message);
  result.insert(QStringLiteral("uniqueCells"), uniqueCells);
  result.insert(QStringLiteral("hitRate"), hitRate);
  result.insert(QStringLiteral("escapeRate"), escapeRate);
  return result;
}

bool CanvasOverlayHelper::autoFrameCamera() {
  if (projectModel_ == nullptr || projectModel_->proto() == nullptr) {
    return false;
  }

  const Project* project = projectModel_->proto();
  const System& system = project->system();
  if (system.blends_size() == 0) {
    return false;
  }

  auto rng = std::make_shared<SeededRng>(777777u);
  const core::CameraSystem cameraSystem = toCameraSystem(system);
  core::SystemProcessor processor(cameraSystem.system, rng);
  processor.setLifetime(cameraSystem.lifetime);
  core::SystemParticle particle = processor.createParticle();

  std::vector<float> xs;
  std::vector<float> ys;
  xs.reserve(6000);
  ys.reserve(6000);

  int validCount = 0;
  for (int i = 0; i < 6000; ++i) {
    if (!processor.step(particle)) {
      continue;
    }
    if (!std::isfinite(particle.x()) || !std::isfinite(particle.y()) ||
        std::abs(particle.x()) > 1e4f || std::abs(particle.y()) > 1e4f) {
      particle.lifetime = 0;
      continue;
    }
    ++validCount;
    if (validCount > 40) {
      xs.push_back(particle.x());
      ys.push_back(particle.y());
    }
  }

  if (xs.size() < 50) {
    return false;
  }

  std::sort(xs.begin(), xs.end());
  std::sort(ys.begin(), ys.end());
  const size_t lo = static_cast<size_t>(static_cast<double>(xs.size()) * 0.02);
  const size_t hi = static_cast<size_t>(static_cast<double>(xs.size()) * 0.98);
  const float minX = xs[lo];
  const float maxX = xs[hi];
  const float minY = ys[lo];
  const float maxY = ys[hi];

  const float cx = 0.5f * (minX + maxX);
  const float cy = 0.5f * (minY + maxY);
  const float span = (std::max)((std::max)(maxX - minX, maxY - minY), 0.05f);

  const float w = static_cast<float>((std::max)(1u, project->width()));
  const float h = static_cast<float>((std::max)(1u, project->height()));
  const float aspectAdjust = (std::min)(w, h) / (std::max)(w, h);
  const float scale = (1.65f / span) * aspectAdjust;

  BlendModel* cameraBlend = projectModel_->system()->cameraBlend();
  cameraBlend->setEnabled(true);
  if (cameraBlend->pre() != nullptr) {
    cameraBlend->removePre();
  }
  if (cameraBlend->post() == nullptr) {
    cameraBlend->addPost();
  }
  cameraBlend->post()->setMatrix(scale, 0.0f, -cx * scale, 0.0f, scale,
                                 -cy * scale);
  return true;
}

QStringList CanvasOverlayHelper::prototypePresetNames() const {
  return {
      QStringLiteral("Julia Swirl"),    QStringLiteral("DeJong Vortex"),
      QStringLiteral("Disc Mandala"),   QStringLiteral("Linear Fern IFS"),
      QStringLiteral("Default DeJong"),
  };
}

void CanvasOverlayHelper::loadPrototypePreset(const QString& name) {
  if (projectModel_ == nullptr) return;

  std::unique_ptr<Project> project;

  if (name == QStringLiteral("DeJong Vortex")) {
    project = createBaseProject("Rainbow", 0, 30);
    auto* sys = project->mutable_system();
    setProtoTransform(sys->mutable_camera()->mutable_post(),
                      matFromSrs(0.0f, 0.04f, 0.88f, 0.88f, 0.0f));

    auto* b0 = sys->add_blends();
    b0->set_name("Vortex");
    b0->set_enabled(true);
    b0->set_weight(1.0f);
    b0->mutable_coloring_method()->set_single_color(0.18f);
    setProtoTransform(b0->mutable_pre(),
                      matFromSrs(0.05f, 0.0f, 0.92f, 0.92f, 8.0f));
    addFormula(b0, "DeJong", 0.42f, {-1.929f, -1.756f, -1.841f, -1.973f});
    addFormula(b0, "Disc", 0.68f);

    auto* b1 = sys->add_blends();
    b1->set_name("Enlarger");
    b1->set_enabled(true);
    b1->set_weight(1.25f);
    b1->mutable_coloring_method()->set_single_color(0.78f);
    setProtoTransform(b1->mutable_post(),
                      matFromSrs(0.18f, -0.06f, 0.78f, 0.76f, 22.0f));
    addFormula(b1, "Linear", 1.0f);
  } else if (name == QStringLiteral("Julia Swirl")) {
    project = createBaseProject("Rainbow", 0, 30);
    auto* sys = project->mutable_system();
    setProtoTransform(sys->mutable_camera()->mutable_post(),
                      matFromSrs(0.0f, 0.0f, 0.56f, 0.56f, 0.0f));

    auto* b0 = sys->add_blends();
    b0->set_name("Julia Core");
    b0->set_enabled(true);
    b0->set_weight(1.3f);
    b0->mutable_coloring_method()->set_single_color(0.15f);
    setProtoTransform(b0->mutable_pre(),
                      matFromSrs(-0.42f, 0.22f, 0.84f, 0.84f, 15.0f));
    addFormula(b0, "Julia", 1.0f);

    auto* b1 = sys->add_blends();
    b1->set_name("Swirl Drift");
    b1->set_enabled(true);
    b1->set_weight(0.75f);
    b1->mutable_coloring_method()->set_single_color(0.62f);
    setProtoTransform(b1->mutable_pre(),
                      matFromSrs(0.32f, -0.18f, 0.68f, 0.68f, -28.0f));
    addFormula(b1, "Swirl", 0.55f);
    addFormula(b1, "Linear", 0.45f);

    auto* b2 = sys->add_blends();
    b2->set_name("Spherical Halo");
    b2->set_enabled(true);
    b2->set_weight(0.45f);
    b2->mutable_coloring_method()->set_single_color(0.92f);
    setProtoTransform(b2->mutable_pre(),
                      matFromSrs(-0.15f, -0.35f, 0.62f, 0.62f, 42.0f));
    addFormula(b2, "Spherical", 0.55f);
    addFormula(b2, "Sinusoidal", 0.45f);
  } else if (name == QStringLiteral("Disc Mandala")) {
    project = createBaseProject("BGR", 0, 30);
    auto* sys = project->mutable_system();
    setProtoTransform(sys->mutable_camera()->mutable_post(),
                      matFromSrs(0.0f, 0.0f, 1.15f, 1.15f, 0.0f));

    auto* b0 = sys->add_blends();
    b0->set_name("Petal A");
    b0->set_enabled(true);
    b0->set_weight(1.0f);
    b0->mutable_coloring_method()->set_single_color(0.15f);
    setProtoTransform(b0->mutable_pre(),
                      matFromSrs(0.42f, 0.0f, 0.66f, 0.66f, 20.0f));
    addFormula(b0, "Disc", 0.7f);
    addFormula(b0, "Linear", 0.35f);

    auto* b1 = sys->add_blends();
    b1->set_name("Petal B");
    b1->set_enabled(true);
    b1->set_weight(1.0f);
    b1->mutable_coloring_method()->set_single_color(0.52f);
    setProtoTransform(b1->mutable_pre(),
                      matFromSrs(-0.21f, 0.36f, 0.66f, 0.66f, 140.0f));
    addFormula(b1, "Disc", 0.7f);
    addFormula(b1, "Linear", 0.35f);

    auto* b2 = sys->add_blends();
    b2->set_name("Petal C");
    b2->set_enabled(true);
    b2->set_weight(1.0f);
    b2->mutable_coloring_method()->set_single_color(0.88f);
    setProtoTransform(b2->mutable_pre(),
                      matFromSrs(-0.21f, -0.36f, 0.66f, 0.66f, 260.0f));
    addFormula(b2, "Disc", 0.7f);
    addFormula(b2, "Linear", 0.35f);
  } else if (name == QStringLiteral("Linear Fern IFS")) {
    project = createBaseProject("BGR", 10, 40);
    auto* sys = project->mutable_system();
    setProtoTransform(sys->mutable_camera()->mutable_post(),
                      matFromSrs(0.0f, 0.05f, 0.74f, 0.74f, 0.0f));

    auto* b0 = sys->add_blends();
    b0->set_name("Spiral Spine");
    b0->set_enabled(true);
    b0->set_weight(2.2f);
    b0->mutable_coloring_method()->set_single_color(0.75f);
    setProtoTransform(b0->mutable_post(),
                      {0.82f, 0.05f, 0.0f, -0.05f, 0.82f, 0.24f});
    addFormula(b0, "Linear", 1.0f);

    auto* b1 = sys->add_blends();
    b1->set_name("Left Frond");
    b1->set_enabled(true);
    b1->set_weight(0.65f);
    b1->mutable_coloring_method()->set_single_color(0.35f);
    setProtoTransform(b1->mutable_post(),
                      {0.22f, -0.30f, -0.14f, 0.28f, 0.24f, -0.12f});
    addFormula(b1, "Linear", 1.0f);

    auto* b2 = sys->add_blends();
    b2->set_name("Right Frond");
    b2->set_enabled(true);
    b2->set_weight(0.65f);
    b2->mutable_coloring_method()->set_single_color(0.15f);
    setProtoTransform(b2->mutable_post(),
                      {-0.20f, 0.30f, 0.14f, 0.28f, 0.24f, -0.20f});
    addFormula(b2, "Linear", 1.0f);

    auto* b3 = sys->add_blends();
    b3->set_name("Stem");
    b3->set_enabled(true);
    b3->set_weight(0.25f);
    b3->mutable_coloring_method()->set_single_color(0.95f);
    setProtoTransform(b3->mutable_post(),
                      {0.02f, 0.0f, 0.0f, 0.0f, 0.22f, -0.78f});
    addFormula(b3, "Linear", 1.0f);
  } else {
    // Default DeJong (matches ui/main.cpp)
    project = createBaseProject("BGR", 0, 30);
    auto* sys = project->mutable_system();
    setProtoTransform(sys->mutable_camera()->mutable_post(),
                      {0.5f, 0.0f, 0.25f, 0.0f, 1.0f, 0.5f});

    auto* b0 = sys->add_blends();
    b0->set_name("DeJong");
    b0->set_enabled(true);
    b0->set_weight(1.0f);
    b0->mutable_coloring_method()->set_distance(0.2f);
    addFormula(b0, "DeJong", 1.0f,
               {9.379666578024626e-01f, 1.938709271140397e+00f,
                -1.580897020176053e-01f, -1.430070123635232e+00f});
  }

  projectModel_->setProto(project.release());
}

}  // namespace chaoskit::ui
