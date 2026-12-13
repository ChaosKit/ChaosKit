#ifndef CHAOSKIT_UI_DEBUGINSPECTOR_H
#define CHAOSKIT_UI_DEBUGINSPECTOR_H

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class QLocalSocket;
class QQmlApplicationEngine;
class QQuickWindow;

namespace chaoskit::ui {

class ProjectModel;

// Debug-only local IPC server exposing structured UI inspection and driving
// commands over a newline-delimited JSON protocol (QLocalServer).
class DebugInspector : public QObject {
  Q_OBJECT

 public:
  explicit DebugInspector(QQmlApplicationEngine* engine,
                          ProjectModel* projectModel = nullptr,
                          QObject* parent = nullptr);
  ~DebugInspector() override;

  // Returns true when CLI args (-qmljsdebugger*, --inspect, --inspect-socket=*)
  // or environment variables (CHAOSKIT_INSPECT, CHAOSKIT_INSPECT_SOCKET)
  // request activating the inspector.
  static bool shouldEnable(const QStringList& arguments);

  // Resolves the local server name from CLI args, CHAOSKIT_INSPECT_SOCKET, or
  // a PID-scoped default.
  static QString resolveSocketName(const QStringList& arguments);

  // Path of the discovery metadata file written while the server is active.
  static QString discoveryFilePath();

  // Starts listening on |serverName| (or a resolved default when empty).
  bool start(const QString& serverName = QString(),
             bool writeDiscoveryFile = true);
  void stop();

  [[nodiscard]] bool isListening() const;
  [[nodiscard]] QString serverName() const { return serverName_; }
  [[nodiscard]] QString fullServerName() const;

  // Overrides the target window (primarily for tests using a standalone
  // QQuickWindow instead of QQmlApplicationEngine root objects).
  void setWindow(QQuickWindow* window);

 private slots:
  void handleNewConnection();
  void handleSocketReadyRead();
  void handleSocketDisconnected();

 private:
  [[nodiscard]] QQuickWindow* targetWindow() const;
  [[nodiscard]] QObject* findObjectByName(const QString& name) const;
  void processLine(QLocalSocket* socket, const QByteArray& line);
  void sendResponse(QLocalSocket* socket, const QJsonObject& response);
  void sendOk(QLocalSocket* socket, const QJsonObject& result);
  void sendError(QLocalSocket* socket, const QString& message);

  void handlePing(QLocalSocket* socket);
  void handleState(QLocalSocket* socket);
  void handleTree(QLocalSocket* socket, const QJsonObject& params);
  void handleScreenshot(QLocalSocket* socket, const QJsonObject& params);
  void handleResize(QLocalSocket* socket, const QJsonObject& params);
  void handleClick(QLocalSocket* socket, const QJsonObject& params);
  void handleSetProperty(QLocalSocket* socket, const QJsonObject& params);
  void handleInvoke(QLocalSocket* socket, const QJsonObject& params);
  void handleLoadProject(QLocalSocket* socket, const QJsonObject& params);

  void writeDiscoveryMetadata();
  void cleanupDiscoveryMetadata();

  QPointer<QQmlApplicationEngine> engine_;
  QPointer<ProjectModel> projectModel_;
  QPointer<QQuickWindow> explicitWindow_;
  QLocalServer server_;
  QString serverName_;
  bool ownsDiscoveryFile_ = false;
  QHash<QLocalSocket*, QByteArray> readBuffers_;
};

}  // namespace chaoskit::ui

#endif  // CHAOSKIT_UI_DEBUGINSPECTOR_H
