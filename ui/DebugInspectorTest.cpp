#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <cstdint>
#include <memory>

#include "DebugInspector.h"
#include "chaoskit.pb.h"
#include "models/ColorMapRegistry.h"
#include "models/ModelFactory.h"
#include "models/ProjectModel.h"

namespace chaoskit::ui {
namespace {

std::unique_ptr<Project> createSampleProject(uint32_t width = 256,
                                             uint32_t height = 128) {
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

  auto* formula = blend->add_formulas();
  formula->set_type("Linear");
  formula->mutable_weight()->set_x(1.f);

  return project;
}

class DebugInspectorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    colorMapRegistry_ = std::make_unique<ColorMapRegistry>();
    projectModel_ = modelFactory_.createProjectModel(nullptr);
    projectModel_->colorMap()->setColorMapRegistry(colorMapRegistry_.get());
    projectModel_->setProto(createSampleProject().release());

    window_ = std::make_unique<QQuickWindow>();
    window_->setObjectName(QStringLiteral("testWindow"));
    window_->setTitle(QStringLiteral("Inspector Test"));
    window_->resize(320, 240);

    QQmlComponent component(&engine_);
    component.setData(
        R"QML(
        import QtQuick

        Rectangle {
          id: root
          objectName: "panel"
          width: 320
          height: 240
          color: "#223344"

          property int clickCount: 0
          property string labelText: "initial"

          function addValues(a, b) {
            return a + b;
          }

          function bump() {
            clickCount += 1;
          }

          Text {
            objectName: "statusLabel"
            text: root.labelText
            x: 10
            y: 10
          }

          Rectangle {
            objectName: "actionButton"
            x: 40
            y: 40
            width: 100
            height: 40
            color: "#ff8800"

            MouseArea {
              anchors.fill: parent
              onClicked: root.clickCount += 1
            }
          }
        }
        )QML",
        QUrl());
    ASSERT_TRUE(component.isReady()) << qPrintable(component.errorString());

    rootObject_.reset(component.create());
    auto* rootItem = qobject_cast<QQuickItem*>(rootObject_.get());
    ASSERT_NE(rootItem, nullptr);
    rootItem->setParentItem(window_->contentItem());

    window_->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window_.get()));

    inspector_ = std::make_unique<DebugInspector>(&engine_, projectModel_);
    inspector_->setWindow(window_.get());
    const QString uniqueSocket = QStringLiteral("chaoskit-inspect-test-%1-%2")
                                     .arg(QCoreApplication::applicationPid())
                                     .arg(reinterpret_cast<quintptr>(this));
    ASSERT_TRUE(inspector_->start(uniqueSocket, false));
  }

  void TearDown() override {
    if (inspector_) {
      inspector_->stop();
      inspector_.reset();
    }
    if (window_) {
      window_->close();
      window_.reset();
    }
    rootObject_.reset();
    QCoreApplication::processEvents();
    delete projectModel_;
    projectModel_ = nullptr;
    colorMapRegistry_.reset();
  }

  QJsonObject sendRequest(const QString& command,
                          const QJsonObject& params = QJsonObject()) {
    QJsonObject req;
    req.insert(QStringLiteral("command"), command);
    req.insert(QStringLiteral("params"), params);
    return sendRawLine(QJsonDocument(req).toJson(QJsonDocument::Compact));
  }

  QJsonObject sendRawLine(const QByteArray& rawLine) {
    QLocalSocket socket;
    socket.connectToServer(inspector_->serverName());
    if (!QTest::qWaitFor(
            [&]() { return socket.state() == QLocalSocket::ConnectedState; },
            2000)) {
      return QJsonObject();
    }

    QByteArray payload = rawLine;
    payload.append('\n');
    socket.write(payload);
    socket.flush();

    QByteArray received;
    if (!QTest::qWaitFor(
            [&]() {
              if (socket.bytesAvailable() > 0) {
                received.append(socket.readAll());
              }
              return received.contains('\n');
            },
            5000)) {
      socket.disconnectFromServer();
      return QJsonObject();
    }
    socket.disconnectFromServer();

    const QByteArray line = received.left(received.indexOf('\n'));
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
      return QJsonObject();
    }
    return doc.object();
  }

  QQmlApplicationEngine engine_;
  std::unique_ptr<ColorMapRegistry> colorMapRegistry_;
  ModelFactory modelFactory_;
  ProjectModel* projectModel_ = nullptr;
  std::unique_ptr<QQuickWindow> window_;
  std::unique_ptr<QObject> rootObject_;
  std::unique_ptr<DebugInspector> inspector_;
};

TEST(DebugInspectorActivationTest, DetectsDebuggerAndInspectFlags) {
  const QStringList plainArgs{QStringLiteral("ChaosKit")};
  const QStringList inspectArgs{QStringLiteral("ChaosKit"),
                                QStringLiteral("--inspect")};
  const QStringList socketArgs{QStringLiteral("ChaosKit"),
                               QStringLiteral("--inspect-socket=custom")};
  const QStringList debuggerArgs{
      QStringLiteral("ChaosKit"),
      QStringLiteral("-qmljsdebugger=file:/tmp/sock,block")};
  qunsetenv("CHAOSKIT_INSPECT");
  qunsetenv("CHAOSKIT_INSPECT_SOCKET");

  const bool plainEnabled = DebugInspector::shouldEnable(plainArgs);
  const bool inspectEnabled = DebugInspector::shouldEnable(inspectArgs);
  const bool socketEnabled = DebugInspector::shouldEnable(socketArgs);
  const bool debuggerEnabled = DebugInspector::shouldEnable(debuggerArgs);

  EXPECT_FALSE(plainEnabled);
  EXPECT_TRUE(inspectEnabled);
  EXPECT_TRUE(socketEnabled);
  EXPECT_TRUE(debuggerEnabled);
}

TEST(DebugInspectorActivationTest, ResolvesExplicitSocketNameArgument) {
  const QStringList args{QStringLiteral("ChaosKit"),
                         QStringLiteral("--inspect-socket=my-socket")};

  const QString resolved = DebugInspector::resolveSocketName(args);

  EXPECT_EQ(resolved, QStringLiteral("my-socket"));
}

TEST_F(DebugInspectorTest, PingAndStateReturnWindowAndProjectMetadata) {
  const QJsonObject pingResp = sendRequest(QStringLiteral("ping"));
  const QJsonObject stateResp = sendRequest(QStringLiteral("state"));

  ASSERT_TRUE(pingResp.value(QStringLiteral("ok")).toBool());
  EXPECT_TRUE(pingResp.value(QStringLiteral("result"))
                  .toObject()
                  .value(QStringLiteral("windowReady"))
                  .toBool());
  ASSERT_TRUE(stateResp.value(QStringLiteral("ok")).toBool());
  const QJsonObject result =
      stateResp.value(QStringLiteral("result")).toObject();
  EXPECT_EQ(result.value(QStringLiteral("window"))
                .toObject()
                .value(QStringLiteral("width"))
                .toInt(),
            320);
  EXPECT_EQ(result.value(QStringLiteral("project"))
                .toObject()
                .value(QStringLiteral("width"))
                .toInt(),
            256);
  EXPECT_EQ(result.value(QStringLiteral("project"))
                .toObject()
                .value(QStringLiteral("blendCount"))
                .toInt(),
            1);
}

TEST_F(DebugInspectorTest, TreeDumpsNamedQmlSubtreeWithProperties) {
  QJsonObject params;
  params.insert(QStringLiteral("root"), QStringLiteral("panel"));

  const QJsonObject resp = sendRequest(QStringLiteral("tree"), params);

  ASSERT_TRUE(resp.value(QStringLiteral("ok")).toBool());
  const QJsonObject tree = resp.value(QStringLiteral("result"))
                               .toObject()
                               .value(QStringLiteral("tree"))
                               .toObject();
  EXPECT_EQ(tree.value(QStringLiteral("objectName")).toString(),
            QStringLiteral("panel"));
  const QJsonArray children = tree.value(QStringLiteral("children")).toArray();
  ASSERT_EQ(children.size(), 2);
  EXPECT_EQ(
      children.at(0).toObject().value(QStringLiteral("objectName")).toString(),
      QStringLiteral("statusLabel"));
  EXPECT_EQ(children.at(0)
                .toObject()
                .value(QStringLiteral("props"))
                .toObject()
                .value(QStringLiteral("text"))
                .toString(),
            QStringLiteral("initial"));
}

TEST_F(DebugInspectorTest, SetPropertyAndInvokeMutateNamedObjects) {
  QJsonObject setParams;
  setParams.insert(QStringLiteral("target"), QStringLiteral("panel"));
  setParams.insert(QStringLiteral("property"), QStringLiteral("labelText"));
  setParams.insert(QStringLiteral("value"), QStringLiteral("updated"));

  QJsonObject invokeAddParams;
  invokeAddParams.insert(QStringLiteral("target"), QStringLiteral("panel"));
  invokeAddParams.insert(QStringLiteral("method"), QStringLiteral("addValues"));
  invokeAddParams.insert(QStringLiteral("args"), QJsonArray{17, 25});

  QJsonObject invokeBumpParams;
  invokeBumpParams.insert(QStringLiteral("target"), QStringLiteral("panel"));
  invokeBumpParams.insert(QStringLiteral("method"), QStringLiteral("bump"));

  const QJsonObject setResp =
      sendRequest(QStringLiteral("set_property"), setParams);
  const QJsonObject addResp =
      sendRequest(QStringLiteral("invoke"), invokeAddParams);
  const QJsonObject bumpResp =
      sendRequest(QStringLiteral("invoke"), invokeBumpParams);

  ASSERT_TRUE(setResp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(rootObject_->property("labelText").toString(),
            QStringLiteral("updated"));
  ASSERT_TRUE(addResp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(addResp.value(QStringLiteral("result"))
                .toObject()
                .value(QStringLiteral("returnValue"))
                .toInt(),
            42);
  ASSERT_TRUE(bumpResp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(rootObject_->property("clickCount").toInt(), 1);
}

TEST_F(DebugInspectorTest, ClickDispatchesMouseEventToNamedTarget) {
  QJsonObject params;
  params.insert(QStringLiteral("target"), QStringLiteral("actionButton"));

  const QJsonObject resp = sendRequest(QStringLiteral("click"), params);

  ASSERT_TRUE(resp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(rootObject_->property("clickCount").toInt(), 1);
}

TEST_F(DebugInspectorTest, ResizeAndScreenshotCaptureWindowPng) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  const QString pngPath = tempDir.filePath(QStringLiteral("capture.png"));
  QJsonObject resizeParams;
  resizeParams.insert(QStringLiteral("width"), 400);
  resizeParams.insert(QStringLiteral("height"), 300);
  QJsonObject shotParams;
  shotParams.insert(QStringLiteral("path"), pngPath);
  shotParams.insert(QStringLiteral("wait_frames"), 1);

  const QJsonObject resizeResp =
      sendRequest(QStringLiteral("resize"), resizeParams);
  const QJsonObject shotResp =
      sendRequest(QStringLiteral("screenshot"), shotParams);

  ASSERT_TRUE(resizeResp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(window_->width(), 400);
  EXPECT_EQ(window_->height(), 300);
  ASSERT_TRUE(shotResp.value(QStringLiteral("ok")).toBool());
  const QImage captured(pngPath);
  ASSERT_FALSE(captured.isNull());
  EXPECT_GT(captured.width(), 0);
  EXPECT_GT(captured.height(), 0);
}

TEST_F(DebugInspectorTest, LoadProjectLoadsSavedCkFile) {
  QTemporaryDir tempDir;
  ASSERT_TRUE(tempDir.isValid());
  const QString ckPath = tempDir.filePath(QStringLiteral("saved.ck"));
  projectModel_->setWidth(512);
  projectModel_->setHeight(384);
  ASSERT_TRUE(projectModel_->saveToUrl(QUrl::fromLocalFile(ckPath)));
  projectModel_->setWidth(64);
  projectModel_->setHeight(64);
  QJsonObject params;
  params.insert(QStringLiteral("path"), ckPath);

  const QJsonObject resp = sendRequest(QStringLiteral("load_project"), params);

  ASSERT_TRUE(resp.value(QStringLiteral("ok")).toBool());
  EXPECT_EQ(projectModel_->width(), 512u);
  EXPECT_EQ(projectModel_->height(), 384u);
}

TEST_F(DebugInspectorTest, ReturnsErrorsForInvalidJsonAndUnknownCommand) {
  const QJsonObject invalidResp = sendRawLine("{not-json");
  const QJsonObject unknownResp = sendRequest(QStringLiteral("no_such_cmd"));

  EXPECT_FALSE(invalidResp.value(QStringLiteral("ok")).toBool());
  EXPECT_FALSE(invalidResp.value(QStringLiteral("error")).toString().isEmpty());
  EXPECT_FALSE(unknownResp.value(QStringLiteral("ok")).toBool());
  EXPECT_FALSE(unknownResp.value(QStringLiteral("error")).toString().isEmpty());
}

}  // namespace
}  // namespace chaoskit::ui

int main(int argc, char** argv) {
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleMock(&argc, argv);
  return RUN_ALL_TESTS();
}
