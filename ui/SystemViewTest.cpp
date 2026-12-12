#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <QColor>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QSizeF>
#include <QTemporaryDir>
#include <QTest>
#include <QVariant>
#include <QtGlobal>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include "SystemView.h"
#include "chaoskit.pb.h"
#include "models/BlendModel.h"
#include "models/ColorMapRegistry.h"
#include "models/ColoringMethodModel.h"
#include "models/FormulaModel.h"
#include "models/ModelFactory.h"
#include "models/ProjectModel.h"
#include "models/SystemModel.h"
#include "models/TransformModel.h"

namespace chaoskit::ui {
namespace {

std::unique_ptr<Project> createTestProjectProto(uint32_t width = 32,
                                                uint32_t height = 32) {
  auto project = std::make_unique<Project>();
  project->set_gamma(2.2f);
  project->set_exposure(0.f);
  project->set_vibrancy(0.f);
  project->set_width(width);
  project->set_height(height);
  project->mutable_color_map()->set_name("BGR");

  auto* system = project->mutable_system();
  system->set_min_lifetime(0);
  system->set_max_lifetime(20);

  auto* blend = system->add_blends();
  blend->set_enabled(true);
  blend->set_weight(1.f);
  blend->mutable_coloring_method()->set_single_color(0.5f);

  // Constant-origin DeJong / simple contractive Linear blend so particles
  // stay finite and plot reliably near (0, 0).
  auto* formula = blend->add_formulas();
  formula->set_type("Linear");
  formula->mutable_weight()->set_x(1.f);

  auto* pre = blend->mutable_pre();
  pre->set_m11(0.5f);
  pre->set_m22(0.5f);
  pre->set_m31(0.f);
  pre->set_m32(0.f);

  return project;
}

class SystemViewTest : public ::testing::Test {
 protected:
  void SetUp() override {
    colorMapRegistry_ = std::make_unique<ColorMapRegistry>();
    projectModel_ = modelFactory_.createProjectModel(nullptr);
    projectModel_->colorMap()->setColorMapRegistry(colorMapRegistry_.get());
    projectModel_->setProto(createTestProjectProto().release());

    window_ = std::make_unique<QQuickWindow>();
    window_->resize(64, 64);

    view_ = new SystemView(window_->contentItem());
    view_->setModel(projectModel_);
    view_->setSize(QSizeF(static_cast<double>(projectModel_->width()),
                          static_cast<double>(projectModel_->height())));

    window_->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window_.get()));
  }

  void TearDown() override {
    if (view_ != nullptr) {
      view_->setRunning(false);
      view_->setModel(nullptr);
    }
    if (window_) {
      window_->close();
      window_.reset();
    }
    QCoreApplication::processEvents();
    view_ = nullptr;
    delete projectModel_;
    projectModel_ = nullptr;
    colorMapRegistry_.reset();
  }

  std::unique_ptr<ColorMapRegistry> colorMapRegistry_;
  ModelFactory modelFactory_;
  ProjectModel* projectModel_ = nullptr;
  std::unique_ptr<QQuickWindow> window_;
  SystemView* view_ = nullptr;
};

QImage exportProjectImage(SystemView* view, const QString& path) {
  QSignalSpy succeededSpy(view, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(view, &SystemView::imageExportFailed);
  view->exportImage(path);
  if (!QTest::qWaitFor([&]() { return succeededSpy.size() == 1; }, 5000) ||
      failedSpy.size() != 0) {
    return QImage();
  }
  return QImage(path);
}

int countNonBlackPixels(const QImage& image) {
  int count = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor px = image.pixelColor(x, y);
      if (px.red() > 0 || px.green() > 0 || px.blue() > 0) {
        ++count;
      }
    }
  }
  return count;
}

TEST_F(SystemViewTest, ExposesConvergenceDefaults) {
  const double targetIpp = view_->targetIterationsPerPixel();
  const bool infinite = view_->infiniteAccumulation();
  const double currentIpp = view_->currentIterationsPerPixel();
  const bool converged = view_->converged();
  const bool running = view_->running();

  EXPECT_DOUBLE_EQ(targetIpp, 1000.0);
  EXPECT_FALSE(infinite);
  EXPECT_DOUBLE_EQ(currentIpp, 0.0);
  EXPECT_FALSE(converged);
  EXPECT_FALSE(running);
}

TEST_F(SystemViewTest, RejectsInvalidTargetIterationsPerPixel) {
  QSignalSpy targetSpy(view_, &SystemView::targetIterationsPerPixelChanged);

  view_->setTargetIterationsPerPixel(0.0);
  view_->setTargetIterationsPerPixel(-10.0);
  view_->setTargetIterationsPerPixel(std::numeric_limits<double>::quiet_NaN());
  view_->setTargetIterationsPerPixel(std::numeric_limits<double>::infinity());

  EXPECT_DOUBLE_EQ(view_->targetIterationsPerPixel(), 1000.0);
  EXPECT_EQ(targetSpy.size(), 0);
}

TEST_F(SystemViewTest,
       UsesGpuComputeWhenSupportedAndClearsHistogramWhilePaused) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
#if defined(Q_OS_MACOS)
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return view_->gpuComputeActive(); }, 5000));
#endif
  view_->setTargetIterationsPerPixel(5.0);

  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));

  if (view_->gpuComputeActive()) {
    EXPECT_EQ(view_->compiledPipelineCount(), 1u);
    EXPECT_FALSE(view_->driver()->isRunning());
    EXPECT_EQ(view_->driver()->plottedIterations(), 0u);
  } else {
    EXPECT_EQ(view_->compiledPipelineCount(), 0u);
  }

  // Pause and clear: the exported frame must become completely black without
  // advancing accumulation.
  QSignalSpy succeededSpy(view_, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(view_, &SystemView::imageExportFailed);
  const QString clearedPath = tempDir.filePath("cleared_paused.png");

  view_->setRunning(false);
  view_->clear();
  const quint64 plottedAfterClear = view_->plottedIterations();
  const double ippAfterClear = view_->currentIterationsPerPixel();
  view_->exportImage(clearedPath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 1; }, 5000));

  EXPECT_EQ(plottedAfterClear, 0u);
  EXPECT_DOUBLE_EQ(ippAfterClear, 0.0);
  EXPECT_EQ(failedSpy.size(), 0);
  const QImage clearedImg(clearedPath);
  ASSERT_FALSE(clearedImg.isNull());
  EXPECT_EQ(clearedImg.size(), QSize(32, 32));
  EXPECT_EQ(countNonBlackPixels(clearedImg), 0);
  EXPECT_EQ(view_->plottedIterations(), 0u);
}

TEST_F(SystemViewTest,
       ConvergesAtTargetIppAndStopsAccumulatingAfterPresentingFrame) {
  view_->setTargetIterationsPerPixel(5.0);
  ASSERT_DOUBLE_EQ(view_->targetIterationsPerPixel(), 5.0);
  QSignalSpy convergedSpy(view_, &SystemView::convergedChanged);
  QSignalSpy ippSpy(view_, &SystemView::currentIterationsPerPixelChanged);
  QSignalSpy runningSpy(view_, &SystemView::runningChanged);
  QSignalSpy frameSpy(window_.get(), &QQuickWindow::frameSwapped);
  const int framesBeforeRun = frameSpy.size();

  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() { return view_->converged() && frameSpy.size() > framesBeforeRun; },
      5000));
  const QImage grabbed = window_->grabWindow();
  const double convergedIpp = view_->currentIterationsPerPixel();
  const quint64 convergedPlotted = view_->plottedIterations();
  QTest::qWait(200);

  EXPECT_TRUE(view_->converged());
  EXPECT_TRUE(view_->running());
  EXPECT_EQ(runningSpy.size(), 1);
  EXPECT_EQ(convergedSpy.size(), 1);
  EXPECT_GE(ippSpy.size(), 1);
  EXPECT_GE(convergedIpp, 5.0);
  EXPECT_FALSE(view_->driver()->isRunning());
  ASSERT_FALSE(grabbed.isNull());
  EXPECT_GT(countNonBlackPixels(grabbed), 0);
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), convergedIpp);
  EXPECT_EQ(view_->plottedIterations(), convergedPlotted);
}

TEST_F(SystemViewTest, VisualEditsResetAndResumeWhenRunning) {
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  const double ippBeforeToneMap = view_->currentIterationsPerPixel();

  // Tone-mapping adjustments while converged must not reset accumulation.
  projectModel_->setGamma(1.8f);
  projectModel_->setExposure(0.5f);
  projectModel_->setVibrancy(0.4f);

  EXPECT_TRUE(view_->converged());
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), ippBeforeToneMap);

  auto verifyVisualEditResetsAndConverges = [&](const char* label,
                                                auto&& edit) {
    SCOPED_TRACE(label);

    edit();
    const bool convergedImmediately = view_->converged();
    const double ippImmediately = view_->currentIterationsPerPixel();
    const bool runningImmediately = view_->running();
    const bool reconverged =
        QTest::qWaitFor([&]() { return view_->converged(); }, 5000);

    EXPECT_FALSE(convergedImmediately);
    EXPECT_DOUBLE_EQ(ippImmediately, 0.0);
    EXPECT_TRUE(runningImmediately);
    EXPECT_TRUE(reconverged);
  };

  verifyVisualEditResetsAndConverges(
      "minLifetime", [&]() { projectModel_->system()->setMinLifetime(1); });
  verifyVisualEditResetsAndConverges(
      "colorMap", [&]() { projectModel_->colorMap()->setName("Rainbow"); });
  verifyVisualEditResetsAndConverges("width",
                                     [&]() { projectModel_->setWidth(40); });
  verifyVisualEditResetsAndConverges("height",
                                     [&]() { projectModel_->setHeight(40); });
  verifyVisualEditResetsAndConverges("clear", [&]() { view_->clear(); });

  projectModel_->reset();

  EXPECT_FALSE(view_->converged());
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), 0.0);
  EXPECT_TRUE(view_->running());
}

TEST_F(SystemViewTest, VisualEditsResetWithoutResumingWhenManuallyPaused) {
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  view_->setRunning(false);
  ASSERT_FALSE(view_->running());
  ASSERT_TRUE(view_->converged());

  auto verifyEditStaysPausedAndZero = [&](const char* label, auto&& edit) {
    SCOPED_TRACE(label);

    edit();
    const bool runningImmediately = view_->running();
    const bool convergedImmediately = view_->converged();
    const double ippImmediately = view_->currentIterationsPerPixel();
    QTest::qWait(150);

    EXPECT_FALSE(runningImmediately);
    EXPECT_FALSE(convergedImmediately);
    EXPECT_DOUBLE_EQ(ippImmediately, 0.0);
    EXPECT_FALSE(view_->running());
    EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), 0.0);
    EXPECT_EQ(view_->plottedIterations(), 0u);
    EXPECT_FALSE(view_->driver()->isRunning());
  };

  verifyEditStaysPausedAndZero(
      "minLifetime", [&]() { projectModel_->system()->setMinLifetime(2); });

  // Accumulate partially, pause again, then edit color map, width, and clear.
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() { return view_->currentIterationsPerPixel() > 0.0; }, 5000));
  view_->setRunning(false);
  ASSERT_FALSE(view_->running());

  verifyEditStaysPausedAndZero(
      "colorMap", [&]() { projectModel_->colorMap()->setName("Rainbow"); });
  verifyEditStaysPausedAndZero("width", [&]() { projectModel_->setWidth(24); });
  verifyEditStaysPausedAndZero("clear", [&]() { view_->clear(); });
}

TEST_F(SystemViewTest,
       RaisingTargetOrEnablingInfiniteResumesWithoutClearingHistogram) {
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  const double ippAtFirst = view_->currentIterationsPerPixel();
  const quint64 plottedAtFirst = view_->plottedIterations();
  ASSERT_GE(ippAtFirst, 5.0);
  double minObservedIpp = ippAtFirst;
  auto conn = QObject::connect(
      view_, &SystemView::currentIterationsPerPixelChanged, [&]() {
        minObservedIpp =
            (std::min)(minObservedIpp, view_->currentIterationsPerPixel());
      });

  // Raising target above current IPP clears converged and resumes losslessly.
  view_->setTargetIterationsPerPixel(25.0);
  const bool convergedAfterRaise = view_->converged();
  const double ippAfterRaise = view_->currentIterationsPerPixel();
  const quint64 plottedAfterRaise = view_->plottedIterations();
  const bool runningAfterRaise = view_->running();
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));

  EXPECT_FALSE(convergedAfterRaise);
  EXPECT_DOUBLE_EQ(ippAfterRaise, ippAtFirst);
  EXPECT_EQ(plottedAfterRaise, plottedAtFirst);
  EXPECT_TRUE(runningAfterRaise);
  EXPECT_GE(view_->currentIterationsPerPixel(), 25.0);
  EXPECT_GT(view_->plottedIterations(), plottedAtFirst);
  EXPECT_GE(minObservedIpp, ippAtFirst);

  // Enabling infinite accumulation resumes without clearing or converging.
  const double ippBeforeInfinite = view_->currentIterationsPerPixel();

  view_->setInfiniteAccumulation(true);
  const bool convergedAfterInfinite = view_->converged();
  const double ippImmediatelyInfinite = view_->currentIterationsPerPixel();
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() {
        return view_->currentIterationsPerPixel() > ippBeforeInfinite + 5.0;
      },
      5000));

  EXPECT_TRUE(view_->infiniteAccumulation());
  EXPECT_FALSE(convergedAfterInfinite);
  EXPECT_DOUBLE_EQ(ippImmediatelyInfinite, ippBeforeInfinite);
  EXPECT_FALSE(view_->converged());

  // Disabling infinite accumulation while already above target converges
  // immediately without clearing.
  const double ippBeforeFinite = view_->currentIterationsPerPixel();

  view_->setInfiniteAccumulation(false);

  EXPECT_FALSE(view_->infiniteAccumulation());
  EXPECT_TRUE(view_->converged());
  EXPECT_TRUE(view_->running());
  EXPECT_FALSE(view_->driver()->isRunning());
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), ippBeforeFinite);

  // Raising target very high resumes, then lowering below current IPP
  // immediately converges again without clearing.
  view_->setTargetIterationsPerPixel(100000.0);
  ASSERT_FALSE(view_->converged());
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() {
        return view_->currentIterationsPerPixel() > ippBeforeFinite + 5.0;
      },
      5000));
  ASSERT_FALSE(view_->converged());
  const double ippBeforeLower = view_->currentIterationsPerPixel();

  view_->setTargetIterationsPerPixel(10.0);

  EXPECT_TRUE(view_->converged());
  EXPECT_FALSE(view_->driver()->isRunning());
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), ippBeforeLower);
  EXPECT_GE(minObservedIpp, ippAtFirst);

  QObject::disconnect(conn);
}

TEST_F(SystemViewTest, RejectsInvalidExportPathsAndMissingModel) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  QSignalSpy succeededSpy(view_, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(view_, &SystemView::imageExportFailed);
  const QString badPath = tempDir.filePath("missing_subdir/export.png");
  const QString noModelPath = tempDir.filePath("no_model.png");

  view_->exportImage(QString());
  ASSERT_TRUE(QTest::qWaitFor([&]() { return failedSpy.size() == 1; }, 5000));
  view_->exportImage(badPath);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return failedSpy.size() == 2; }, 5000));
  view_->setModel(nullptr);
  view_->exportImage(noModelPath);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return failedSpy.size() == 3; }, 5000));
  view_->setModel(projectModel_);

  EXPECT_EQ(succeededSpy.size(), 0);
  EXPECT_FALSE(failedSpy.at(0).at(1).toString().isEmpty());
  EXPECT_EQ(failedSpy.at(1).at(0).toString(), badPath);
  EXPECT_FALSE(failedSpy.at(1).at(1).toString().isEmpty());
  EXPECT_FALSE(QFileInfo::exists(badPath));
  EXPECT_EQ(failedSpy.at(2).at(0).toString(), noModelPath);
  EXPECT_FALSE(failedSpy.at(2).at(1).toString().isEmpty());
}

TEST_F(SystemViewTest, ExportsExactProjectDimensionsWithNonBlackContent) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  QSignalSpy succeededSpy(view_, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(view_, &SystemView::imageExportFailed);
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  const QString goodPath = tempDir.filePath("render.png");

  view_->exportImage(goodPath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 1; }, 5000));

  EXPECT_EQ(failedSpy.size(), 0);
  EXPECT_EQ(succeededSpy.at(0).at(0).toString(), goodPath);
  const QImage exported(goodPath);
  ASSERT_FALSE(exported.isNull());
  EXPECT_EQ(exported.width(), static_cast<int>(projectModel_->width()));
  EXPECT_EQ(exported.height(), static_cast<int>(projectModel_->height()));
  EXPECT_GT(countNonBlackPixels(exported), 0);
}

TEST_F(SystemViewTest,
       ExportsWhilePausedOrConvergedWithoutAdvancingOrClearing) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  QSignalSpy succeededSpy(view_, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(view_, &SystemView::imageExportFailed);

  // 1. Export while paused mid-accumulation (below target IPP).
  view_->setTargetIterationsPerPixel(100000.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() { return view_->currentIterationsPerPixel() >= 1.0; }, 5000));
  view_->setRunning(false);
  ASSERT_FALSE(view_->running());
  ASSERT_FALSE(view_->converged());
  QTest::qWait(50);
  const double pausedIpp = view_->currentIterationsPerPixel();
  const quint64 pausedPlotted = view_->plottedIterations();
  ASSERT_GT(pausedPlotted, 0u);
  ASSERT_FALSE(view_->driver()->isRunning());
  const QString pausedPath1 = tempDir.filePath("paused_1.png");
  const QString pausedPath2 = tempDir.filePath("paused_2.png");

  view_->exportImage(pausedPath1);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 1; }, 5000));
  QTest::qWait(150);
  view_->exportImage(pausedPath2);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 2; }, 5000));

  EXPECT_EQ(failedSpy.size(), 0);
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), pausedIpp);
  EXPECT_EQ(view_->plottedIterations(), pausedPlotted);
  EXPECT_FALSE(view_->running());
  EXPECT_FALSE(view_->converged());
  EXPECT_FALSE(view_->driver()->isRunning());
  const QImage pausedImg1(pausedPath1);
  const QImage pausedImg2(pausedPath2);
  ASSERT_FALSE(pausedImg1.isNull());
  ASSERT_FALSE(pausedImg2.isNull());
  EXPECT_EQ(pausedImg1.size(), QSize(32, 32));
  EXPECT_EQ(pausedImg1, pausedImg2);

  // Tone-mapping edits while paused take effect on export without altering IPP.
  const QString pausedBrightPath = tempDir.filePath("paused_bright.png");

  projectModel_->setExposure(1.2f);
  view_->exportImage(pausedBrightPath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 3; }, 5000));

  EXPECT_EQ(view_->plottedIterations(), pausedPlotted);
  const QImage pausedBrightImg(pausedBrightPath);
  ASSERT_FALSE(pausedBrightImg.isNull());
  EXPECT_NE(pausedBrightImg, pausedImg1);

  // 2. Export while converged (running == true, converged == true).
  projectModel_->setExposure(0.0f);
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  QTest::qWait(50);
  const double convergedIpp = view_->currentIterationsPerPixel();
  const quint64 convergedPlotted = view_->plottedIterations();
  ASSERT_FALSE(view_->driver()->isRunning());
  const QString convPath1 = tempDir.filePath("converged_1.png");
  const QString convPath2 = tempDir.filePath("converged_2.png");

  view_->exportImage(convPath1);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 4; }, 5000));
  QTest::qWait(150);
  view_->exportImage(convPath2);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 5; }, 5000));

  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), convergedIpp);
  EXPECT_EQ(view_->plottedIterations(), convergedPlotted);
  EXPECT_TRUE(view_->converged());
  EXPECT_FALSE(view_->driver()->isRunning());
  EXPECT_EQ(QImage(convPath1), QImage(convPath2));

  // 3. Export while actively accumulating.
  view_->setInfiniteAccumulation(true);
  ASSERT_TRUE(QTest::qWaitFor(
      [&]() { return view_->currentIterationsPerPixel() > convergedIpp + 2.0; },
      5000));
  const QString activePath = tempDir.filePath("active.png");

  view_->exportImage(activePath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 6; }, 5000));

  EXPECT_EQ(failedSpy.size(), 0);
  const QImage activeImg(activePath);
  ASSERT_FALSE(activeImg.isNull());
  EXPECT_EQ(activeImg.size(), QSize(32, 32));
}

TEST_F(SystemViewTest,
       ExportDimensionsIgnoreZoomTranslationScaleAndWindowSize) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  constexpr uint32_t kProjectWidth = 120;
  constexpr uint32_t kProjectHeight = 80;
  projectModel_->setWidth(kProjectWidth);
  projectModel_->setHeight(kProjectHeight);
  // Host SystemView inside a scaled QML container with non-unit zoom,
  // non-zero translation, and non-unit scale inside a smaller window.
  qmlRegisterType<SystemView>("ChaosKitTest", 1, 0, "TestSystemView");
  QQmlEngine engine;
  QQmlComponent component(&engine);
  component.setData(
      R"QML(
      import QtQuick
      import ChaosKitTest

      Item {
        id: container
        property real zoom: 3.5
        property real tx: 180.0
        property real ty: -120.0
        property real itemScale: 0.5
        property alias systemView: view

        width: 50
        height: 40
        scale: 2.25

        TestSystemView {
          id: view
          width: 120
          height: 80
          scale: container.itemScale
          transform: [
            Scale {
              origin.x: view.width * 0.5
              origin.y: view.height * 0.5
              xScale: container.zoom
              yScale: container.zoom
            },
            Translate {
              x: container.tx
              y: container.ty
            }
          ]
        }
      }
      )QML",
      QUrl());
  ASSERT_TRUE(component.isReady()) << qPrintable(component.errorString());
  std::unique_ptr<QObject> rootObj(component.create());
  auto* container = qobject_cast<QQuickItem*>(rootObj.get());
  ASSERT_NE(container, nullptr);
  auto* qmlView = container->property("systemView").value<SystemView*>();
  ASSERT_NE(qmlView, nullptr);
  window_->resize(50, 40);
  container->setParentItem(window_->contentItem());
  qmlView->setModel(projectModel_);
  qmlView->setTargetIterationsPerPixel(5.0);
  qmlView->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return qmlView->converged(); }, 5000));
  QTest::qWait(50);
  const quint64 settledDriverPlotted = qmlView->driver()->plottedIterations();
  QSignalSpy succeededSpy(qmlView, &SystemView::imageExportSucceeded);
  QSignalSpy failedSpy(qmlView, &SystemView::imageExportFailed);
  const QString transformedPath = tempDir.filePath("transformed.png");
  const QString baselinePath = tempDir.filePath("baseline.png");

  qmlView->exportImage(transformedPath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 1; }, 5000));
  const quint64 plottedAfterTransformedExport =
      qmlView->driver()->plottedIterations();
  container->setScale(1.0);
  container->setProperty("itemScale", 1.0);
  container->setProperty("zoom", 1.0);
  container->setProperty("tx", 0.0);
  container->setProperty("ty", 0.0);
  window_->resize(160, 120);
  QCoreApplication::processEvents();
  qmlView->exportImage(baselinePath);
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return succeededSpy.size() == 2; }, 5000));

  EXPECT_EQ(failedSpy.size(), 0);
  EXPECT_EQ(plottedAfterTransformedExport, settledDriverPlotted);
  const QImage transformedImg(transformedPath);
  const QImage baselineImg(baselinePath);
  ASSERT_FALSE(transformedImg.isNull());
  ASSERT_FALSE(baselineImg.isNull());
  EXPECT_EQ(transformedImg.width(), static_cast<int>(kProjectWidth));
  EXPECT_EQ(transformedImg.height(), static_cast<int>(kProjectHeight));
  // Verify the contractive fractal stays centered in the exported image rather
  // than shifted or clipped by viewport pan/zoom.
  const QColor centerPx =
      transformedImg.pixelColor(kProjectWidth / 2, kProjectHeight / 2);
  EXPECT_GT(centerPx.red() + centerPx.green() + centerPx.blue(), 0);
  EXPECT_EQ(transformedImg, baselineImg);

  qmlView->setRunning(false);
  qmlView->setModel(nullptr);
}

std::unique_ptr<Project> createMultiFeatureProjectProto() {
  auto project = std::make_unique<Project>();
  project->set_gamma(2.2f);
  project->set_exposure(0.f);
  project->set_vibrancy(0.f);
  project->set_width(32);
  project->set_height(32);
  project->mutable_color_map()->set_name("BGR");

  auto* system = project->mutable_system();
  system->set_min_lifetime(0);
  system->set_max_lifetime(20);

  // Blend 0: contractive affine + DeJong + Linear formulas + SingleColor.
  auto* blend0 = system->add_blends();
  blend0->set_enabled(true);
  blend0->set_weight(1.f);
  blend0->mutable_coloring_method()->set_single_color(0.15f);
  auto* pre0 = blend0->mutable_pre();
  pre0->set_m11(0.25f);
  pre0->set_m22(0.25f);
  pre0->set_m31(0.f);
  pre0->set_m32(0.f);

  auto* dejong = blend0->add_formulas();
  dejong->set_type("DeJong");
  dejong->mutable_weight()->set_x(1.f);
  dejong->mutable_weight()->set_y(1.f);
  dejong->add_params(0.9379667f);
  dejong->add_params(1.9387093f);
  dejong->add_params(-0.1580897f);
  dejong->add_params(-1.4300701f);

  auto* linear0 = blend0->add_formulas();
  linear0->set_type("Linear");
  linear0->mutable_weight()->set_x(0.05f);
  linear0->mutable_weight()->set_y(0.05f);

  // Blend 1: tiny weight initially, located near (-0.5, -0.5).
  auto* blend1 = system->add_blends();
  blend1->set_enabled(true);
  blend1->set_weight(0.01f);
  blend1->mutable_coloring_method()->set_single_color(0.15f);
  auto* pre1 = blend1->mutable_pre();
  pre1->set_m11(0.25f);
  pre1->set_m22(0.25f);
  pre1->set_m31(-0.5f);
  pre1->set_m32(-0.5f);

  auto* linear1 = blend1->add_formulas();
  linear1->set_type("Linear");
  linear1->mutable_weight()->set_x(1.f);
  linear1->mutable_weight()->set_y(1.f);

  return project;
}

TEST_F(SystemViewTest,
       ContinuousEditsAndColorMapSwitchUpdateOutputWithoutRecompiling) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  projectModel_->setProto(createMultiFeatureProjectProto().release());
  view_->setTargetIterationsPerPixel(25.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  const quint64 baselineCompileCount = view_->compiledPipelineCount();
  if (view_->gpuComputeActive()) {
    ASSERT_GE(baselineCompileCount, 1u);
  }
  QImage prevImg =
      exportProjectImage(view_, tempDir.filePath("00_baseline.png"));
  ASSERT_FALSE(prevImg.isNull());
  auto* system = projectModel_->system();
  auto* blend0 = system->blends()->at(0);
  auto* blend1 = system->blends()->at(1);
  auto* dejong = blend0->formulas()->at(0);
  auto* linear0 = blend0->formulas()->at(1);

  auto verifyContinuousMutation = [&](const char* tag, auto&& mutator,
                                      bool expectPixelDiff) {
    SCOPED_TRACE(tag);

    mutator();
    const bool convergedImmediately = view_->converged();
    const double ippImmediately = view_->currentIterationsPerPixel();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
    const QImage nextImg =
        exportProjectImage(view_, tempDir.filePath(QString("%1.png").arg(tag)));

    EXPECT_FALSE(convergedImmediately);
    EXPECT_DOUBLE_EQ(ippImmediately, 0.0);
    EXPECT_EQ(view_->compiledPipelineCount(), baselineCompileCount);
    ASSERT_FALSE(nextImg.isNull());
    if (expectPixelDiff) {
      EXPECT_NE(nextImg, prevImg);
    }
    prevImg = nextImg;
  };

  verifyContinuousMutation(
      "01_affine", [&]() { blend0->pre()->setTranslationX(0.35f); }, true);
  verifyContinuousMutation(
      "02_formula_param", [&]() { dejong->setParam(0, -1.8f); }, true);
  verifyContinuousMutation(
      "03_blend_weight", [&]() { blend1->setWeight(25.0f); }, true);

  // Restore blend0 dominance before testing blend0's formula & coloring.
  blend1->setWeight(0.01f);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  prevImg = exportProjectImage(view_, tempDir.filePath("03b_restored.png"));
  ASSERT_FALSE(prevImg.isNull());
  ASSERT_EQ(view_->compiledPipelineCount(), baselineCompileCount);

  verifyContinuousMutation(
      "04_formula_weight", [&]() { linear0->setWeight(2.0f); }, true);
  verifyContinuousMutation(
      "05_coloring_param",
      [&]() { blend0->coloringMethod()->setParameter(0.5f); }, true);
  verifyContinuousMutation(
      "06a_lifetime_max", [&]() { system->setMaxLifetime(1); }, true);
  verifyContinuousMutation(
      "06b_lifetime_max_restore", [&]() { system->setMaxLifetime(20); }, true);
  verifyContinuousMutation(
      "06c_lifetime_min", [&]() { system->setMinLifetime(12); }, true);
  verifyContinuousMutation(
      "06d_lifetime_infinite_on", [&]() { system->setInfiniteLifetime(true); },
      false);
  verifyContinuousMutation(
      "06e_lifetime_infinite_off",
      [&]() { system->setInfiniteLifetime(false); }, false);
  verifyContinuousMutation(
      "07_colormap", [&]() { projectModel_->colorMap()->setName("Rainbow"); },
      true);
}

TEST_F(SystemViewTest,
       ToneMappingEditsUpdateOutputWithoutClearingOrRecompiling) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  // Use a non-achromatic color coordinate so vibrancy alters RGB saturation.
  projectModel_->system()->blends()->at(0)->coloringMethod()->setParameter(
      0.2f);
  view_->setTargetIterationsPerPixel(25.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  const quint64 plottedBefore = view_->plottedIterations();
  const double ippBefore = view_->currentIterationsPerPixel();
  const quint64 compilesBefore = view_->compiledPipelineCount();
  ASSERT_GT(plottedBefore, 0u);
  const QImage baseImg =
      exportProjectImage(view_, tempDir.filePath("base.png"));
  ASSERT_FALSE(baseImg.isNull());

  projectModel_->setGamma(1.1f);
  const QImage gammaImg =
      exportProjectImage(view_, tempDir.filePath("gamma.png"));
  projectModel_->setExposure(1.8f);
  const QImage exposureImg =
      exportProjectImage(view_, tempDir.filePath("exposure.png"));
  projectModel_->setVibrancy(1.0f);
  const QImage vibrancyImg =
      exportProjectImage(view_, tempDir.filePath("vibrancy.png"));

  EXPECT_TRUE(view_->converged());
  EXPECT_EQ(view_->plottedIterations(), plottedBefore);
  EXPECT_DOUBLE_EQ(view_->currentIterationsPerPixel(), ippBefore);
  EXPECT_EQ(view_->compiledPipelineCount(), compilesBefore);
  ASSERT_FALSE(gammaImg.isNull());
  ASSERT_FALSE(exposureImg.isNull());
  ASSERT_FALSE(vibrancyImg.isNull());
  EXPECT_NE(gammaImg, baseImg);
  EXPECT_NE(exposureImg, gammaImg);
  EXPECT_NE(vibrancyImg, exposureImg);
}

TEST_F(SystemViewTest,
       StructuralSystemEditsCompileUnseenAndReuseCachedPipelines) {
#if defined(Q_OS_MACOS)
  ASSERT_TRUE(
      QTest::qWaitFor([&]() { return view_->gpuComputeActive(); }, 5000));
#endif
  if (!view_->gpuComputeActive()) {
    GTEST_SKIP() << "Pipeline compilation test requires QRhi::Compute support";
  }
  view_->setTargetIterationsPerPixel(5.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  quint64 expectedCompiles = view_->compiledPipelineCount();
  ASSERT_EQ(expectedCompiles, 1u);
  auto* system = projectModel_->system();
  auto* blend0 = system->blends()->at(0);
  auto* formula0 = blend0->formulas()->at(0);

  auto verifyStructuralEdit = [&](const char* label, auto&& edit,
                                  bool expectNewCompile) {
    SCOPED_TRACE(label);
    if (expectNewCompile) {
      ++expectedCompiles;
    }

    edit();
    ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));

    EXPECT_EQ(view_->compiledPipelineCount(), expectedCompiles);
  };

  // 1. Add blend -> compiles unseen pipeline; delete -> reuses initial cache.
  verifyStructuralEdit("add_blend", [&]() { system->addBlend(); }, true);
  verifyStructuralEdit(
      "delete_blend", [&]() { system->deleteBlendAt(1); }, false);

  // 2. Add formula -> compiles unseen; delete formula -> reuses cached.
  verifyStructuralEdit(
      "add_formula", [&]() { blend0->addFormula("Sinusoidal"); }, true);
  verifyStructuralEdit(
      "delete_formula", [&]() { blend0->deleteFormulaAt(1); }, false);

  // 3. Change formula type -> compiles unseen; revert -> reuses cached.
  verifyStructuralEdit(
      "formula_type_spherical", [&]() { formula0->setType("Spherical"); },
      true);
  verifyStructuralEdit(
      "formula_type_linear", [&]() { formula0->setType("Linear"); }, false);

  // 4. Change Coloring Method type -> compiles unseen; revert -> reuses cached.
  verifyStructuralEdit(
      "coloring_distance", [&]() { blend0->coloringMethod()->setTypeIndex(2); },
      true);
  verifyStructuralEdit(
      "coloring_single", [&]() { blend0->coloringMethod()->setTypeIndex(1); },
      false);

  // 5. Toggle Camera on -> compiles unseen; adding pre changes AST once;
  // continuous Camera transform edit does not recompile; revert reuses cache.
  verifyStructuralEdit(
      "camera_enable", [&]() { system->cameraBlend()->setEnabled(true); },
      true);
  verifyStructuralEdit(
      "camera_add_pre", [&]() { system->cameraBlend()->addPre(); }, true);
  verifyStructuralEdit(
      "camera_translate_pre",
      [&]() { system->cameraBlend()->pre()->setTranslationX(0.25f); }, false);
  verifyStructuralEdit(
      "camera_remove_pre", [&]() { system->cameraBlend()->removePre(); },
      false);
  verifyStructuralEdit(
      "camera_disable", [&]() { system->cameraBlend()->setEnabled(false); },
      false);

  // 6. Toggle Isolated Blend on -> compiles unseen; clear -> reuses cached.
  verifyStructuralEdit(
      "isolate_blend",
      [&]() {
        auto isolatedProto = std::make_unique<Project>(*projectModel_->proto());
        isolatedProto->mutable_system()->mutable_isolated_blend()->set_index(0);
        projectModel_->setProto(isolatedProto.release());
      },
      true);
  verifyStructuralEdit(
      "clear_isolate_blend",
      [&]() {
        auto unisolatedProto =
            std::make_unique<Project>(*projectModel_->proto());
        unisolatedProto->mutable_system()->clear_isolated_blend();
        projectModel_->setProto(unisolatedProto.release());
      },
      false);

  // 7. Toggle Blend enabled on a 2-blend structure -> compiles unseen, then
  // disabling reuses the 1-blend cache and re-enabling reuses the 2-blend
  // cache.
  verifyStructuralEdit(
      "add_second_blend_with_swirl",
      [&]() {
        system->addBlend();
        system->blends()->at(1)->addFormula("Swirl");
      },
      true);
  verifyStructuralEdit(
      "disable_second_blend",
      [&]() { system->blends()->at(1)->setEnabled(false); }, false);
  verifyStructuralEdit(
      "reenable_second_blend",
      [&]() { system->blends()->at(1)->setEnabled(true); }, false);
}

TEST_F(
    SystemViewTest,
    AdaptiveDispatchAccumulatesWithoutTimerAndPausedColorMapEditClearsBlack) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  // 64x64 at 150 IPP = 614,400 iterations, requiring multiple adaptive frames
  // driven solely by QQuickRhiItemRenderer::update() without any QML Timer.
  projectModel_->setWidth(64);
  projectModel_->setHeight(64);
  view_->setTargetIterationsPerPixel(150.0);
  QSignalSpy frameSpy(window_.get(), &QQuickWindow::frameSwapped);
  const int initialFrames = frameSpy.size();

  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));

  EXPECT_GT(frameSpy.size(), initialFrames);
  EXPECT_GE(view_->currentIterationsPerPixel(), 150.0);

  // Pause and switch ColorMap: must clear HistogramSSBO + CounterSSBO to black
  // without compiling shaders or stepping particles.
  const quint64 compilesAfterRun = view_->compiledPipelineCount();

  view_->setRunning(false);
  projectModel_->colorMap()->setName("Rainbow");
  const quint64 plottedAfterSwitch = view_->plottedIterations();
  const double ippAfterSwitch = view_->currentIterationsPerPixel();
  const QImage clearedImg =
      exportProjectImage(view_, tempDir.filePath("paused_colormap_clear.png"));

  EXPECT_EQ(plottedAfterSwitch, 0u);
  EXPECT_DOUBLE_EQ(ippAfterSwitch, 0.0);
  ASSERT_FALSE(clearedImg.isNull());
  EXPECT_EQ(clearedImg.size(), QSize(64, 64));
  EXPECT_EQ(countNonBlackPixels(clearedImg), 0);
  EXPECT_EQ(view_->plottedIterations(), 0u);
  EXPECT_EQ(view_->compiledPipelineCount(), compilesAfterRun);
}

std::unique_ptr<Project> createQuadraticProjectProto() {
  auto project = std::make_unique<Project>();
  project->set_gamma(2.2f);
  project->set_exposure(0.f);
  project->set_vibrancy(0.f);
  project->set_width(64);
  project->set_height(64);
  project->mutable_color_map()->set_name("Rainbow");

  auto* system = project->mutable_system();
  system->set_min_lifetime(0);
  system->set_max_lifetime(-1);
  system->mutable_initial_transform()->set_m11(0.5f);
  system->mutable_initial_transform()->set_m22(0.5f);

  auto* blend = system->add_blends();
  blend->set_enabled(true);
  blend->set_weight(1.f);
  blend->mutable_coloring_method()->set_distance(0.2f);
  blend->mutable_pre()->set_m11(1.f);
  blend->mutable_pre()->set_m22(1.f);
  blend->mutable_post()->set_m11(1.f);
  blend->mutable_post()->set_m22(1.f);

  auto* formula = blend->add_formulas();
  formula->set_type("Quadratic");
  formula->mutable_weight()->set_x(1.f);
  formula->mutable_weight()->set_y(1.f);
  const float params[] = {-0.3426902f,   0.0111925136f, -0.474016398f,
                          -0.365768552f, -1.11398947f,  -0.00851197448f,
                          0.252567828f,  0.220981747f,  -1.53484643f,
                          0.348529458f,  0.737327933f,  0.599440217f};
  for (float p : params) {
    formula->add_params(p);
  }

  auto* camera = system->mutable_camera();
  camera->set_enabled(true);
  camera->mutable_pre()->set_m11(1.f);
  camera->mutable_pre()->set_m22(1.f);
  camera->mutable_post()->set_m11(0.4f);
  camera->mutable_post()->set_m22(0.4f);

  return project;
}

TEST_F(SystemViewTest,
       RapidAndPostConvergenceEditsNeverConvergePrematurelyFromStaleCounter) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  projectModel_->setProto(createQuadraticProjectProto().release());
  window_->resize(256, 256);
  view_->setSize(QSizeF(256, 256));
  view_->setTargetIterationsPerPixel(200.0);
  view_->setRunning(true);
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000));
  auto* system = projectModel_->system();
  auto* pre = system->blends()->at(0)->pre();
  const QImage baselineImg =
      exportProjectImage(view_, tempDir.filePath("baseline.png"));
  ASSERT_FALSE(baselineImg.isNull());
  const int baselineNonBlack = countNonBlackPixels(baselineImg);
  const int minBaselineNonBlack =
      (baselineImg.width() * baselineImg.height()) / 40;
  ASSERT_GT(baselineNonBlack, minBaselineNonBlack);
  QSignalSpy frameSpy(window_.get(), &QQuickWindow::frameSwapped);

  // Part A: Pure UI edits without exportImage inside the loop.
  // 1. Post-convergence cycling between maxLifetime 30 and infinite.
  for (int i = 0; i < 10; ++i) {
    SCOPED_TRACE(::testing::Message() << "lifetime_cycle=" << i);
    const int framesAtEdit = frameSpy.size();

    if (i % 2 == 0) {
      system->setInfiniteLifetime(false);
      system->setMaxLifetime(30);
    } else {
      system->setInfiniteLifetime(true);
    }
    const bool convergedImmediately = view_->converged();
    const double ippImmediately = view_->currentIterationsPerPixel();
    const bool reconverged =
        QTest::qWaitFor([&]() { return view_->converged(); }, 5000);

    EXPECT_FALSE(convergedImmediately);
    EXPECT_DOUBLE_EQ(ippImmediately, 0.0);
    ASSERT_TRUE(reconverged)
        << "Stalled waiting for convergence (ipp="
        << view_->currentIterationsPerPixel()
        << ", frames=" << (frameSpy.size() - framesAtEdit) << ")";
    EXPECT_GE(frameSpy.size() - framesAtEdit, 5)
        << "Premature convergence in too few frames (ipp="
        << view_->currentIterationsPerPixel() << ")";
  }

  // 2. Rapid bursts of pre-transform & lifetime edits across in-flight frames.
  for (int burst = 0; burst < 10; ++burst) {
    SCOPED_TRACE(::testing::Message() << "burst=" << burst);

    pre->setScaleX(1.0f + 0.01f * static_cast<float>((burst % 5) + 1));
    QTest::qWait((burst % 4) * 5);
    if ((burst % 2) == 0) {
      system->setMaxLifetime(30);
    } else {
      system->setInfiniteLifetime(true);
    }
    QTest::qWait((burst % 3) * 4);
    const int framesAtFinalEdit = frameSpy.size();
    pre->setScaleX(1.0f);
    const bool convergedImmediately = view_->converged();
    const bool reconverged =
        QTest::qWaitFor([&]() { return view_->converged(); }, 5000);

    EXPECT_FALSE(convergedImmediately);
    ASSERT_TRUE(reconverged)
        << "Stalled after rapid edit (ipp="
        << view_->currentIterationsPerPixel()
        << ", frames=" << (frameSpy.size() - framesAtFinalEdit) << ")";
    EXPECT_GE(frameSpy.size() - framesAtFinalEdit, 5)
        << "Premature convergence after rapid edit (ipp="
        << view_->currentIterationsPerPixel() << ")";
  }

  const QImage partAImg =
      exportProjectImage(view_, tempDir.filePath("part_a_final.png"));
  ASSERT_FALSE(partAImg.isNull());
  EXPECT_GT(countNonBlackPixels(partAImg), baselineNonBlack / 2);

  // Part B: Toggling maxLifetime/infinite directly after exportImage
  // (burst 9 left isInfiniteLifetime == true, so switch to 30 then infinite).
  system->setMaxLifetime(30);
  const bool convergedAfterFinite = view_->converged();
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000))
      << "Stalled after exportImage + setMaxLifetime(30) (ipp="
      << view_->currentIterationsPerPixel() << ")";
  system->setInfiniteLifetime(true);
  const bool convergedAfterInfinite = view_->converged();
  ASSERT_TRUE(QTest::qWaitFor([&]() { return view_->converged(); }, 5000))
      << "Stalled after exportImage + setInfiniteLifetime(true) (ipp="
      << view_->currentIterationsPerPixel() << ")";
  const QImage partBImg =
      exportProjectImage(view_, tempDir.filePath("part_b_final.png"));

  EXPECT_FALSE(convergedAfterFinite);
  EXPECT_FALSE(convergedAfterInfinite);
  ASSERT_FALSE(partBImg.isNull());
  EXPECT_GT(countNonBlackPixels(partBImg), baselineNonBlack / 2);
}

}  // namespace
}  // namespace chaoskit::ui

int main(int argc, char** argv) {
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleMock(&argc, argv);
  return RUN_ALL_TESTS();
}
