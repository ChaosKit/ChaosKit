#include "DebugInspector.h"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QMetaMethod>
#include <QMetaObject>
#include <QMetaProperty>
#include <QMetaType>
#include <QMouseEvent>
#include <QPointF>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <vector>

#include "SystemView.h"
#include "models/ColorMapModel.h"
#include "models/ProjectModel.h"
#include "models/SystemModel.h"

namespace chaoskit::ui {

namespace {

Q_LOGGING_CATEGORY(debugInspectorLog, "DebugInspector");

constexpr int kMaxWaitFrames = 30;
constexpr std::chrono::milliseconds kScreenshotTimeout(2000);
constexpr int kMaxInvokeArgs = 4;

bool isTruthyEnv(const QByteArray& value) {
  if (value.isEmpty()) {
    return false;
  }
  const QByteArray lower = value.trimmed().toLower();
  return lower != "0" && lower != "false" && lower != "no" && lower != "off";
}

QJsonValue variantToJson(const QVariant& value) {
  if (!value.isValid() || value.isNull()) {
    return QJsonValue::Null;
  }
  switch (value.typeId()) {
    case QMetaType::Bool:
      return QJsonValue(value.toBool());
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::UInt:
    case QMetaType::ULongLong:
      return QJsonValue(value.toLongLong());
    case QMetaType::Float:
    case QMetaType::Double:
      return QJsonValue(value.toDouble());
    case QMetaType::QString:
      return QJsonValue(value.toString());
    case QMetaType::QUrl:
      return QJsonValue(value.toUrl().toString());
    default: {
      const QJsonValue converted = QJsonValue::fromVariant(value);
      if (!converted.isUndefined() && !converted.isNull()) {
        return converted;
      }
      return QJsonValue(value.toString());
    }
  }
}

QJsonObject serializeItemProps(const QQuickItem* item) {
  static const std::array<const char*, 10> kInspectedProperties = {
      "text",  "title",  "checked",         "currentIndex", "value",
      "count", "opened", "placeholderText", "running",      "active"};

  QJsonObject props;
  const QMetaObject* meta = item->metaObject();
  for (const char* propName : kInspectedProperties) {
    const int idx = meta->indexOfProperty(propName);
    if (idx < 0) {
      continue;
    }
    const QMetaProperty prop = meta->property(idx);
    if (!prop.isReadable()) {
      continue;
    }
    const QVariant val = prop.read(item);
    if (!val.isValid()) {
      continue;
    }
    if (val.typeId() == QMetaType::QString && val.toString().isEmpty()) {
      continue;
    }
    props.insert(QString::fromLatin1(propName), variantToJson(val));
  }
  return props;
}

QJsonObject serializeItemTree(const QQuickItem* item, int depth, int maxDepth,
                              bool visibleOnly) {
  QJsonObject node;
  node.insert(QStringLiteral("class"),
              QString::fromLatin1(item->metaObject()->className()));
  if (!item->objectName().isEmpty()) {
    node.insert(QStringLiteral("objectName"), item->objectName());
  }
  node.insert(QStringLiteral("visible"), item->isVisible());
  node.insert(QStringLiteral("enabled"), item->isEnabled());
  node.insert(QStringLiteral("opacity"), item->opacity());
  if (item->clip()) {
    node.insert(QStringLiteral("clip"), true);
  }
  if (item->z() != 0.0) {
    node.insert(QStringLiteral("z"), item->z());
  }
  node.insert(QStringLiteral("x"), item->x());
  node.insert(QStringLiteral("y"), item->y());
  node.insert(QStringLiteral("width"), item->width());
  node.insert(QStringLiteral("height"), item->height());

  const QRectF sceneRect =
      item->mapRectToScene(QRectF(0.0, 0.0, item->width(), item->height()));
  QJsonObject scene;
  scene.insert(QStringLiteral("x"), sceneRect.x());
  scene.insert(QStringLiteral("y"), sceneRect.y());
  scene.insert(QStringLiteral("width"), sceneRect.width());
  scene.insert(QStringLiteral("height"), sceneRect.height());
  node.insert(QStringLiteral("scene"), scene);

  const QJsonObject props = serializeItemProps(item);
  if (!props.isEmpty()) {
    node.insert(QStringLiteral("props"), props);
  }

  if (maxDepth < 0 || depth < maxDepth) {
    QJsonArray children;
    for (const QQuickItem* child : item->childItems()) {
      if (child == nullptr) {
        continue;
      }
      if (visibleOnly && !child->isVisible()) {
        continue;
      }
      children.append(
          serializeItemTree(child, depth + 1, maxDepth, visibleOnly));
    }
    if (!children.isEmpty()) {
      node.insert(QStringLiteral("children"), children);
    }
  }

  return node;
}

QObject* findNamedObjectRecursive(QObject* root, const QString& name) {
  if (root == nullptr) {
    return nullptr;
  }
  if (root->objectName() == name) {
    return root;
  }
  if (auto* direct = root->findChild<QObject*>(name)) {
    return direct;
  }
  if (auto* item = qobject_cast<QQuickItem*>(root)) {
    for (QQuickItem* child : item->childItems()) {
      if (QObject* found = findNamedObjectRecursive(child, name)) {
        return found;
      }
    }
  }
  return nullptr;
}

SystemView* findSystemViewRecursive(QQuickItem* root) {
  if (root == nullptr) {
    return nullptr;
  }
  if (auto* view = qobject_cast<SystemView*>(root)) {
    return view;
  }
  for (QQuickItem* child : root->childItems()) {
    if (SystemView* found = findSystemViewRecursive(child)) {
      return found;
    }
  }
  return nullptr;
}

bool prepareMetaArgument(const QMetaType& paramType, const QJsonValue& jsonVal,
                         QVariant* storage, QMetaMethodArgument* outArg) {
  *storage = jsonVal.toVariant();
  if (paramType.id() == QMetaType::QVariant) {
    *outArg = QMetaMethodArgument{paramType.iface(), paramType.name(), storage};
    return true;
  }
  if (!storage->convert(paramType)) {
    return false;
  }
  *outArg = QMetaMethodArgument{paramType.iface(), paramType.name(),
                                storage->constData()};
  return true;
}

}  // namespace

DebugInspector::DebugInspector(QQmlApplicationEngine* engine,
                               ProjectModel* projectModel, QObject* parent)
    : QObject(parent), engine_(engine), projectModel_(projectModel) {
  connect(&server_, &QLocalServer::newConnection, this,
          &DebugInspector::handleNewConnection);
}

DebugInspector::~DebugInspector() { stop(); }

bool DebugInspector::shouldEnable(const QStringList& arguments) {
  for (const QString& arg : arguments) {
    if (arg == QStringLiteral("--inspect") ||
        arg.startsWith(QStringLiteral("--inspect-socket=")) ||
        arg.startsWith(QStringLiteral("-qmljsdebugger"))) {
      return true;
    }
  }

  if (isTruthyEnv(qgetenv("CHAOSKIT_INSPECT"))) {
    return true;
  }
  if (!qgetenv("CHAOSKIT_INSPECT_SOCKET").trimmed().isEmpty()) {
    return true;
  }
  return false;
}

QString DebugInspector::resolveSocketName(const QStringList& arguments) {
  const QString prefix = QStringLiteral("--inspect-socket=");
  for (const QString& arg : arguments) {
    if (arg.startsWith(prefix)) {
      const QString value = arg.mid(prefix.size()).trimmed();
      if (!value.isEmpty()) {
        return value;
      }
    }
  }

  const QString envName =
      QString::fromUtf8(qgetenv("CHAOSKIT_INSPECT_SOCKET")).trimmed();
  if (!envName.isEmpty()) {
    return envName;
  }

  return QStringLiteral("chaoskit-inspect-%1")
      .arg(QCoreApplication::applicationPid());
}

QString DebugInspector::discoveryFilePath() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
      .filePath(QStringLiteral("chaoskit-inspect-latest.json"));
}

bool DebugInspector::start(const QString& serverName, bool writeDiscoveryFile) {
  stop();

  serverName_ = serverName.isEmpty()
                    ? resolveSocketName(QCoreApplication::arguments())
                    : serverName;

  server_.setSocketOptions(QLocalServer::UserAccessOption);
  QLocalServer::removeServer(serverName_);

  if (!server_.listen(serverName_)) {
    qCWarning(debugInspectorLog,
              "Failed to start UI inspection server on '%s': %s",
              qPrintable(serverName_), qPrintable(server_.errorString()));
    serverName_.clear();
    return false;
  }

  if (writeDiscoveryFile) {
    writeDiscoveryMetadata();
  }

  qCInfo(debugInspectorLog, "UI inspection server listening on %s",
         qPrintable(server_.fullServerName()));
  return true;
}

void DebugInspector::stop() {
  for (auto it = readBuffers_.begin(); it != readBuffers_.end(); ++it) {
    if (QLocalSocket* sock = it.key()) {
      sock->disconnect(this);
      sock->close();
      sock->deleteLater();
    }
  }
  readBuffers_.clear();

  if (server_.isListening()) {
    server_.close();
  }
  if (!serverName_.isEmpty()) {
    QLocalServer::removeServer(serverName_);
    serverName_.clear();
  }
  cleanupDiscoveryMetadata();
}

bool DebugInspector::isListening() const { return server_.isListening(); }

QString DebugInspector::fullServerName() const {
  return server_.fullServerName();
}

void DebugInspector::setWindow(QQuickWindow* window) {
  explicitWindow_ = window;
}

QQuickWindow* DebugInspector::targetWindow() const {
  if (explicitWindow_) {
    return explicitWindow_.data();
  }
  if (!engine_) {
    return nullptr;
  }
  for (QObject* root : engine_->rootObjects()) {
    if (auto* window = qobject_cast<QQuickWindow*>(root)) {
      return window;
    }
  }
  return nullptr;
}

QObject* DebugInspector::findObjectByName(const QString& name) const {
  if (name.isEmpty()) {
    return nullptr;
  }
  if (QQuickWindow* window = targetWindow()) {
    if (window->objectName() == name) {
      return window;
    }
    if (QObject* found = findNamedObjectRecursive(window, name)) {
      return found;
    }
    if (QObject* found =
            findNamedObjectRecursive(window->contentItem(), name)) {
      return found;
    }
  }
  if (engine_) {
    for (QObject* root : engine_->rootObjects()) {
      if (QObject* found = findNamedObjectRecursive(root, name)) {
        return found;
      }
    }
  }
  return nullptr;
}

void DebugInspector::handleNewConnection() {
  while (server_.hasPendingConnections()) {
    QLocalSocket* socket = server_.nextPendingConnection();
    if (socket == nullptr) {
      continue;
    }
    readBuffers_.insert(socket, QByteArray());
    connect(socket, &QLocalSocket::readyRead, this,
            &DebugInspector::handleSocketReadyRead);
    connect(socket, &QLocalSocket::disconnected, this,
            &DebugInspector::handleSocketDisconnected);
  }
}

void DebugInspector::handleSocketReadyRead() {
  auto* socket = qobject_cast<QLocalSocket*>(sender());
  if (socket == nullptr) {
    return;
  }

  QByteArray& buffer = readBuffers_[socket];
  buffer.append(socket->readAll());

  int newlineIdx = buffer.indexOf('\n');
  while (newlineIdx >= 0) {
    const QByteArray line = buffer.left(newlineIdx).trimmed();
    buffer.remove(0, newlineIdx + 1);
    if (!line.isEmpty()) {
      processLine(socket, line);
    }
    if (!readBuffers_.contains(socket)) {
      return;
    }
    newlineIdx = buffer.indexOf('\n');
  }
}

void DebugInspector::handleSocketDisconnected() {
  auto* socket = qobject_cast<QLocalSocket*>(sender());
  if (socket == nullptr) {
    return;
  }
  readBuffers_.remove(socket);
  socket->deleteLater();
}

void DebugInspector::processLine(QLocalSocket* socket, const QByteArray& line) {
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    sendError(socket, QStringLiteral("Invalid JSON request: %1")
                          .arg(parseError.errorString()));
    return;
  }

  const QJsonObject req = doc.object();
  const QString command = req.value(QStringLiteral("command")).toString();
  const QJsonObject params = req.value(QStringLiteral("params")).toObject();

  if (command == QStringLiteral("ping")) {
    handlePing(socket);
  } else if (command == QStringLiteral("state")) {
    handleState(socket);
  } else if (command == QStringLiteral("tree")) {
    handleTree(socket, params);
  } else if (command == QStringLiteral("screenshot")) {
    handleScreenshot(socket, params);
  } else if (command == QStringLiteral("resize")) {
    handleResize(socket, params);
  } else if (command == QStringLiteral("click")) {
    handleClick(socket, params);
  } else if (command == QStringLiteral("set_property")) {
    handleSetProperty(socket, params);
  } else if (command == QStringLiteral("invoke")) {
    handleInvoke(socket, params);
  } else if (command == QStringLiteral("load_project")) {
    handleLoadProject(socket, params);
  } else {
    sendError(socket, QStringLiteral("Unknown command: %1").arg(command));
  }
}

void DebugInspector::sendResponse(QLocalSocket* socket,
                                  const QJsonObject& response) {
  if (socket == nullptr || socket->state() != QLocalSocket::ConnectedState) {
    return;
  }
  QByteArray payload = QJsonDocument(response).toJson(QJsonDocument::Compact);
  payload.append('\n');
  socket->write(payload);
  socket->flush();
}

void DebugInspector::sendOk(QLocalSocket* socket, const QJsonObject& result) {
  QJsonObject response;
  response.insert(QStringLiteral("ok"), true);
  response.insert(QStringLiteral("result"), result);
  sendResponse(socket, response);
}

void DebugInspector::sendError(QLocalSocket* socket, const QString& message) {
  QJsonObject response;
  response.insert(QStringLiteral("ok"), false);
  response.insert(QStringLiteral("error"), message);
  sendResponse(socket, response);
}

void DebugInspector::handlePing(QLocalSocket* socket) {
  QJsonObject result;
  result.insert(QStringLiteral("pid"),
                static_cast<qint64>(QCoreApplication::applicationPid()));
  result.insert(QStringLiteral("socket"), server_.fullServerName());
  result.insert(QStringLiteral("windowReady"), targetWindow() != nullptr);
  sendOk(socket, result);
}

void DebugInspector::handleState(QLocalSocket* socket) {
  QJsonObject result;

  if (QQuickWindow* window = targetWindow()) {
    QJsonObject winObj;
    winObj.insert(QStringLiteral("title"), window->title());
    winObj.insert(QStringLiteral("x"), window->x());
    winObj.insert(QStringLiteral("y"), window->y());
    winObj.insert(QStringLiteral("width"), window->width());
    winObj.insert(QStringLiteral("height"), window->height());
    winObj.insert(QStringLiteral("devicePixelRatio"),
                  window->devicePixelRatio());
    winObj.insert(QStringLiteral("visible"), window->isVisible());
    winObj.insert(QStringLiteral("active"), window->isActive());
    result.insert(QStringLiteral("window"), winObj);

    if (SystemView* view = findSystemViewRecursive(window->contentItem())) {
      QJsonObject viewObj;
      viewObj.insert(QStringLiteral("running"), view->running());
      viewObj.insert(QStringLiteral("converged"), view->converged());
      viewObj.insert(QStringLiteral("currentIterationsPerPixel"),
                     view->currentIterationsPerPixel());
      viewObj.insert(QStringLiteral("targetIterationsPerPixel"),
                     view->targetIterationsPerPixel());
      viewObj.insert(QStringLiteral("infiniteAccumulation"),
                     view->infiniteAccumulation());
      viewObj.insert(QStringLiteral("gpuComputeActive"),
                     view->gpuComputeActive());
      viewObj.insert(QStringLiteral("compiledPipelineCount"),
                     static_cast<qint64>(view->compiledPipelineCount()));
      result.insert(QStringLiteral("systemView"), viewObj);
    }
  }

  if (projectModel_) {
    QJsonObject projObj;
    projObj.insert(QStringLiteral("name"), projectModel_->name());
    projObj.insert(QStringLiteral("fileUrl"),
                   projectModel_->fileUrl().toString());
    projObj.insert(QStringLiteral("modified"), projectModel_->modified());
    projObj.insert(QStringLiteral("width"),
                   static_cast<int>(projectModel_->width()));
    projObj.insert(QStringLiteral("height"),
                   static_cast<int>(projectModel_->height()));
    projObj.insert(QStringLiteral("gamma"), projectModel_->gamma());
    projObj.insert(QStringLiteral("exposure"), projectModel_->exposure());
    projObj.insert(QStringLiteral("vibrancy"), projectModel_->vibrancy());
    if (projectModel_->colorMap() != nullptr) {
      projObj.insert(QStringLiteral("colorMap"),
                     projectModel_->colorMap()->name());
    }
    if (projectModel_->system() != nullptr &&
        projectModel_->system()->blends() != nullptr) {
      projObj.insert(QStringLiteral("blendCount"),
                     projectModel_->system()->blends()->count());
    }
    result.insert(QStringLiteral("project"), projObj);
  }

  sendOk(socket, result);
}

void DebugInspector::handleTree(QLocalSocket* socket,
                                const QJsonObject& params) {
  QQuickWindow* window = targetWindow();
  if (window == nullptr || window->contentItem() == nullptr) {
    sendError(socket, QStringLiteral("No active QQuickWindow"));
    return;
  }

  QQuickItem* rootItem = window->contentItem();
  const QString rootName = params.value(QStringLiteral("root")).toString();
  if (!rootName.isEmpty()) {
    QObject* found = findObjectByName(rootName);
    rootItem = qobject_cast<QQuickItem*>(found);
    if (rootItem == nullptr) {
      sendError(socket,
                QStringLiteral("Root QQuickItem not found: %1").arg(rootName));
      return;
    }
  }

  const int maxDepth = params.value(QStringLiteral("max_depth")).toInt(-1);
  const bool visibleOnly =
      params.value(QStringLiteral("visible_only")).toBool(false);

  QJsonObject result;
  result.insert(QStringLiteral("tree"),
                serializeItemTree(rootItem, 0, maxDepth, visibleOnly));
  sendOk(socket, result);
}

void DebugInspector::handleScreenshot(QLocalSocket* socket,
                                      const QJsonObject& params) {
  QQuickWindow* window = targetWindow();
  if (window == nullptr) {
    sendError(socket, QStringLiteral("No active QQuickWindow"));
    return;
  }

  const QString path =
      params.value(QStringLiteral("path")).toString().trimmed();
  if (path.isEmpty()) {
    sendError(socket, QStringLiteral("Missing required parameter: path"));
    return;
  }

  const int waitFrames = std::clamp(
      params.value(QStringLiteral("wait_frames")).toInt(1), 0, kMaxWaitFrames);

  QPointer<QLocalSocket> socketPtr(socket);
  QPointer<QQuickWindow> windowPtr(window);

  auto captureNow = [this, socketPtr, windowPtr, path]() {
    if (!socketPtr) {
      return;
    }
    if (!windowPtr) {
      sendError(socketPtr.data(),
                QStringLiteral("Window closed before capture"));
      return;
    }

    const QFileInfo info(path);
    const QDir parentDir = info.dir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral("."))) {
      sendError(socketPtr.data(),
                QStringLiteral("Failed to create directory: %1")
                    .arg(parentDir.absolutePath()));
      return;
    }

    const QImage image = windowPtr->grabWindow();
    if (image.isNull()) {
      sendError(socketPtr.data(), QStringLiteral("grabWindow() returned null"));
      return;
    }
    if (!image.save(path, "PNG")) {
      sendError(socketPtr.data(),
                QStringLiteral("Failed to save PNG to %1").arg(path));
      return;
    }

    QJsonObject result;
    result.insert(QStringLiteral("path"), info.absoluteFilePath());
    result.insert(QStringLiteral("width"), image.width());
    result.insert(QStringLiteral("height"), image.height());
    result.insert(QStringLiteral("windowWidth"), windowPtr->width());
    result.insert(QStringLiteral("windowHeight"), windowPtr->height());
    result.insert(QStringLiteral("devicePixelRatio"),
                  windowPtr->devicePixelRatio());
    sendOk(socketPtr.data(), result);
  };

  if (waitFrames == 0 || !window->isVisible()) {
    captureNow();
    return;
  }

  struct CaptureState {
    int remaining = 0;
    bool completed = false;
    QMetaObject::Connection frameConn;
    QPointer<QTimer> timeoutTimer;
  };
  auto state = std::make_shared<CaptureState>();
  state->remaining = waitFrames;

  auto finishCapture = [state, captureNow]() {
    if (state->completed) {
      return;
    }
    state->completed = true;
    QObject::disconnect(state->frameConn);
    if (state->timeoutTimer) {
      state->timeoutTimer->stop();
      state->timeoutTimer->deleteLater();
    }
    captureNow();
  };

  state->timeoutTimer = new QTimer(this);
  state->timeoutTimer->setSingleShot(true);
  connect(state->timeoutTimer, &QTimer::timeout, this, finishCapture);

  state->frameConn = connect(window, &QQuickWindow::frameSwapped, this,
                             [state, windowPtr, finishCapture]() {
                               if (state->completed) {
                                 return;
                               }
                               --state->remaining;
                               if (state->remaining <= 0) {
                                 QMetaObject::invokeMethod(
                                     QCoreApplication::instance(),
                                     finishCapture, Qt::QueuedConnection);
                               } else if (windowPtr) {
                                 windowPtr->requestUpdate();
                               }
                             });

  state->timeoutTimer->start(kScreenshotTimeout);
  window->requestUpdate();
}

void DebugInspector::handleResize(QLocalSocket* socket,
                                  const QJsonObject& params) {
  QQuickWindow* window = targetWindow();
  if (window == nullptr) {
    sendError(socket, QStringLiteral("No active QQuickWindow"));
    return;
  }

  const int width = params.value(QStringLiteral("width")).toInt(0);
  const int height = params.value(QStringLiteral("height")).toInt(0);
  if (width <= 0 || height <= 0) {
    sendError(socket,
              QStringLiteral("width and height must be positive integers"));
    return;
  }

  window->resize(width, height);
  window->requestUpdate();

  QJsonObject result;
  result.insert(QStringLiteral("width"), window->width());
  result.insert(QStringLiteral("height"), window->height());
  sendOk(socket, result);
}

void DebugInspector::handleClick(QLocalSocket* socket,
                                 const QJsonObject& params) {
  QQuickWindow* window = targetWindow();
  if (window == nullptr) {
    sendError(socket, QStringLiteral("No active QQuickWindow"));
    return;
  }

  QPointF scenePos;
  const QString targetName = params.value(QStringLiteral("target")).toString();
  if (!targetName.isEmpty()) {
    QObject* obj = findObjectByName(targetName);
    auto* item = qobject_cast<QQuickItem*>(obj);
    if (item == nullptr) {
      sendError(
          socket,
          QStringLiteral("Target QQuickItem not found: %1").arg(targetName));
      return;
    }
    scenePos =
        item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
  } else if (params.contains(QStringLiteral("x")) &&
             params.contains(QStringLiteral("y"))) {
    scenePos = QPointF(params.value(QStringLiteral("x")).toDouble(),
                       params.value(QStringLiteral("y")).toDouble());
  } else {
    sendError(socket,
              QStringLiteral("Provide either 'target' or numeric 'x' and 'y'"));
    return;
  }

  const QString buttonStr =
      params.value(QStringLiteral("button")).toString(QStringLiteral("left"));
  const Qt::MouseButton button =
      (buttonStr == QStringLiteral("right")) ? Qt::RightButton : Qt::LeftButton;
  const QPointF globalPos = window->mapToGlobal(scenePos);

  QMouseEvent pressEvent(QEvent::MouseButtonPress, scenePos, scenePos,
                         globalPos, button, button, Qt::NoModifier);
  QMouseEvent releaseEvent(QEvent::MouseButtonRelease, scenePos, scenePos,
                           globalPos, button, Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(window, &pressEvent);
  QCoreApplication::sendEvent(window, &releaseEvent);
  window->requestUpdate();

  QJsonObject result;
  if (!targetName.isEmpty()) {
    result.insert(QStringLiteral("target"), targetName);
  }
  result.insert(QStringLiteral("x"), scenePos.x());
  result.insert(QStringLiteral("y"), scenePos.y());
  sendOk(socket, result);
}

void DebugInspector::handleSetProperty(QLocalSocket* socket,
                                       const QJsonObject& params) {
  const QString targetName = params.value(QStringLiteral("target")).toString();
  const QString propName = params.value(QStringLiteral("property")).toString();
  if (targetName.isEmpty() || propName.isEmpty() ||
      !params.contains(QStringLiteral("value"))) {
    sendError(socket,
              QStringLiteral("Required parameters: target, property, value"));
    return;
  }

  QObject* obj = findObjectByName(targetName);
  if (obj == nullptr) {
    sendError(socket,
              QStringLiteral("Target object not found: %1").arg(targetName));
    return;
  }

  const QByteArray propUtf8 = propName.toUtf8();
  const int propIdx = obj->metaObject()->indexOfProperty(propUtf8.constData());
  if (propIdx < 0) {
    sendError(socket, QStringLiteral("Property '%1' not found on '%2'")
                          .arg(propName, targetName));
    return;
  }

  const QMetaProperty prop = obj->metaObject()->property(propIdx);
  if (!prop.isWritable()) {
    sendError(socket, QStringLiteral("Property '%1' on '%2' is read-only")
                          .arg(propName, targetName));
    return;
  }

  QVariant value = params.value(QStringLiteral("value")).toVariant();
  if (!obj->setProperty(propUtf8.constData(), value)) {
    sendError(
        socket,
        QStringLiteral("Failed to set '%1' on '%2'").arg(propName, targetName));
    return;
  }

  if (QQuickWindow* window = targetWindow()) {
    window->requestUpdate();
  }

  QJsonObject result;
  result.insert(QStringLiteral("target"), targetName);
  result.insert(QStringLiteral("property"), propName);
  result.insert(QStringLiteral("value"),
                variantToJson(obj->property(propUtf8.constData())));
  sendOk(socket, result);
}

void DebugInspector::handleInvoke(QLocalSocket* socket,
                                  const QJsonObject& params) {
  const QString targetName = params.value(QStringLiteral("target")).toString();
  const QString methodName = params.value(QStringLiteral("method")).toString();
  const QJsonArray argsJson = params.value(QStringLiteral("args")).toArray();

  if (targetName.isEmpty() || methodName.isEmpty()) {
    sendError(socket, QStringLiteral("Required parameters: target, method"));
    return;
  }
  if (argsJson.size() > kMaxInvokeArgs) {
    sendError(socket, QStringLiteral("At most %1 arguments are supported")
                          .arg(kMaxInvokeArgs));
    return;
  }

  QObject* obj = findObjectByName(targetName);
  if (obj == nullptr) {
    sendError(socket,
              QStringLiteral("Target object not found: %1").arg(targetName));
    return;
  }

  const QMetaObject* meta = obj->metaObject();
  const QByteArray methodUtf8 = methodName.toUtf8();
  QMetaMethod matchedMethod;
  for (int i = 0; i < meta->methodCount(); ++i) {
    const QMetaMethod m = meta->method(i);
    if (m.name() == methodUtf8 && m.parameterCount() == argsJson.size()) {
      matchedMethod = m;
      break;
    }
  }
  if (!matchedMethod.isValid()) {
    sendError(socket, QStringLiteral("Method '%1' with %2 arg(s) not found on "
                                     "'%3'")
                          .arg(methodName)
                          .arg(argsJson.size())
                          .arg(targetName));
    return;
  }

  std::vector<QVariant> storage(static_cast<size_t>(argsJson.size()));
  std::vector<QMetaMethodArgument> metaArgs(
      static_cast<size_t>(argsJson.size()));
  for (int i = 0; i < argsJson.size(); ++i) {
    const QMetaType paramType = matchedMethod.parameterMetaType(i);
    if (!prepareMetaArgument(paramType, argsJson.at(i),
                             &storage[static_cast<size_t>(i)],
                             &metaArgs[static_cast<size_t>(i)])) {
      sendError(socket, QStringLiteral("Failed to convert arg %1 to %2")
                            .arg(i)
                            .arg(QString::fromLatin1(paramType.name())));
      return;
    }
  }

  const QMetaType retType = matchedMethod.returnMetaType();
  const bool hasReturn = retType.isValid() && retType.id() != QMetaType::Void;
  QVariant retStorage;
  QTemplatedMetaMethodReturnArgument<void> retArg = {
      {nullptr, nullptr, nullptr}};
  if (hasReturn) {
    if (retType.id() == QMetaType::QVariant) {
      retArg = {{retType.iface(), retType.name(), &retStorage}};
    } else {
      retStorage = QVariant(retType);
      retArg = {{retType.iface(), retType.name(), retStorage.data()}};
    }
  }

  bool invoked = false;
  switch (argsJson.size()) {
    case 0:
      invoked = hasReturn
                    ? matchedMethod.invoke(obj, Qt::DirectConnection, retArg)
                    : matchedMethod.invoke(obj, Qt::DirectConnection);
      break;
    case 1:
      invoked = hasReturn ? matchedMethod.invoke(obj, Qt::DirectConnection,
                                                 retArg, metaArgs[0])
                          : matchedMethod.invoke(obj, Qt::DirectConnection,
                                                 metaArgs[0]);
      break;
    case 2:
      invoked = hasReturn
                    ? matchedMethod.invoke(obj, Qt::DirectConnection, retArg,
                                           metaArgs[0], metaArgs[1])
                    : matchedMethod.invoke(obj, Qt::DirectConnection,
                                           metaArgs[0], metaArgs[1]);
      break;
    case 3:
      invoked =
          hasReturn
              ? matchedMethod.invoke(obj, Qt::DirectConnection, retArg,
                                     metaArgs[0], metaArgs[1], metaArgs[2])
              : matchedMethod.invoke(obj, Qt::DirectConnection, metaArgs[0],
                                     metaArgs[1], metaArgs[2]);
      break;
    case 4:
      invoked = hasReturn ? matchedMethod.invoke(
                                obj, Qt::DirectConnection, retArg, metaArgs[0],
                                metaArgs[1], metaArgs[2], metaArgs[3])
                          : matchedMethod.invoke(obj, Qt::DirectConnection,
                                                 metaArgs[0], metaArgs[1],
                                                 metaArgs[2], metaArgs[3]);
      break;
    default:
      break;
  }

  if (!invoked) {
    sendError(socket, QStringLiteral("Failed to invoke '%1' on '%2'")
                          .arg(methodName, targetName));
    return;
  }

  if (QQuickWindow* window = targetWindow()) {
    window->requestUpdate();
  }

  QJsonObject result;
  result.insert(QStringLiteral("target"), targetName);
  result.insert(QStringLiteral("method"), methodName);
  if (hasReturn) {
    result.insert(QStringLiteral("returnValue"), variantToJson(retStorage));
  }
  sendOk(socket, result);
}

void DebugInspector::handleLoadProject(QLocalSocket* socket,
                                       const QJsonObject& params) {
  if (!projectModel_) {
    sendError(socket, QStringLiteral("No ProjectModel attached"));
    return;
  }

  const QString path =
      params.value(QStringLiteral("path")).toString().trimmed();
  if (path.isEmpty()) {
    sendError(socket, QStringLiteral("Missing required parameter: path"));
    return;
  }

  const QFileInfo info(path);
  if (!info.exists() || !info.isFile()) {
    sendError(socket, QStringLiteral("Project file not found: %1").arg(path));
    return;
  }

  const bool loaded =
      projectModel_->loadFromUrl(QUrl::fromLocalFile(info.absoluteFilePath()));
  if (!loaded) {
    sendError(
        socket,
        QStringLiteral("Failed to load project: %1").arg(info.filePath()));
    return;
  }

  if (QQuickWindow* window = targetWindow()) {
    window->requestUpdate();
  }

  QJsonObject result;
  result.insert(QStringLiteral("loaded"), true);
  result.insert(QStringLiteral("path"), info.absoluteFilePath());
  result.insert(QStringLiteral("name"), projectModel_->name());
  sendOk(socket, result);
}

void DebugInspector::writeDiscoveryMetadata() {
  QJsonObject meta;
  meta.insert(QStringLiteral("socket"), server_.fullServerName());
  meta.insert(QStringLiteral("name"), serverName_);
  meta.insert(QStringLiteral("pid"),
              static_cast<qint64>(QCoreApplication::applicationPid()));

  QFile file(discoveryFilePath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    qCWarning(debugInspectorLog, "Failed to write discovery file %s: %s",
              qPrintable(file.fileName()), qPrintable(file.errorString()));
    return;
  }
  file.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
  file.close();
  ownsDiscoveryFile_ = true;
}

void DebugInspector::cleanupDiscoveryMetadata() {
  if (!ownsDiscoveryFile_) {
    return;
  }
  ownsDiscoveryFile_ = false;

  const QString path = discoveryFilePath();
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  file.close();
  if (!doc.isObject()) {
    return;
  }

  const qint64 recordedPid =
      doc.object().value(QStringLiteral("pid")).toInt(-1);
  if (recordedPid == QCoreApplication::applicationPid()) {
    QFile::remove(path);
  }
}

}  // namespace chaoskit::ui
