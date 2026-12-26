#include <QtQmlTricksPlugin_SmartDataModels.h>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QImageWriter>
#include <QItemSelectionModel>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QRegularExpression>
#include <QSize>
#include <magic_enum/magic_enum.hpp>
#include <memory>
#include "ColorMap.h"
#include "ColorMapPreviewProvider.h"
#ifdef CHAOSKIT_ENABLE_UI_INSPECT
#include "DebugInspector.h"
#endif
#include "FormulaPreviewProvider.h"
#include "library/FormulaType.h"
#include "models/ColorMapRegistry.h"
#include "models/ModelFactory.h"
#include "models/ProjectModel.h"
#include "ui/storage/defaults.h"

using chaoskit::core::ColorMap;
using chaoskit::library::FormulaType;
using chaoskit::ui::ColorMapPreviewProvider;
using chaoskit::ui::ColorMapRegistry;
using chaoskit::ui::FormulaPreviewProvider;
using chaoskit::ui::ModelFactory;

QStringList createFormulaList() {
  QStringList result;
  for (const auto& name : magic_enum::enum_names<FormulaType>()) {
    QString formula = QString::fromUtf8(name.data(), name.size());
    if (formula != QStringLiteral("Invalid")) {
      result.append(formula);
    }
  }
  return result;
}

QStringList createExportFormatList() {
  static const QSet<QByteArray> excludedFormats{
      QByteArrayLiteral("cur"), QByteArrayLiteral("icns"),
      QByteArrayLiteral("ico"), QByteArrayLiteral("wbmp")};
  static const QHash<QByteArray, QString> formatLabels{
      {QByteArrayLiteral("bmp"), QStringLiteral("Windows Bitmap (*.bmp)")},
      {QByteArrayLiteral("heic"),
       QStringLiteral("High Efficiency Image Format (*.heic *.heif)")},
      {QByteArrayLiteral("heif"),
       QStringLiteral("High Efficiency Image Format (*.heic *.heif)")},
      {QByteArrayLiteral("jp2"), QStringLiteral("JPEG 2000 (*.jp2)")},
      {QByteArrayLiteral("jpeg"), QStringLiteral("JPEG (*.jpeg *.jpg)")},
      {QByteArrayLiteral("jpg"), QStringLiteral("JPEG (*.jpeg *.jpg)")},
      {QByteArrayLiteral("pbm"), QStringLiteral("Portable Bitmap (*.pbm)")},
      {QByteArrayLiteral("pgm"), QStringLiteral("Portable Graymap (*.pgm)")},
      {QByteArrayLiteral("png"), QStringLiteral("PNG (*.png)")},
      {QByteArrayLiteral("ppm"), QStringLiteral("Portable Pixmap (*.ppm)")},
      {QByteArrayLiteral("tif"), QStringLiteral("TIFF (*.tif *.tiff)")},
      {QByteArrayLiteral("tiff"), QStringLiteral("TIFF (*.tif *.tiff)")},
      {QByteArrayLiteral("webp"), QStringLiteral("WebP (*.webp)")},
      {QByteArrayLiteral("xbm"), QStringLiteral("X Bitmap (*.xbm)")},
      {QByteArrayLiteral("xpm"), QStringLiteral("X Pixmap (*.xpm)")},
  };

  QStringList result;
  for (const QByteArray& format : QImageWriter::supportedImageFormats()) {
    if (excludedFormats.contains(format)) {
      continue;
    }

    if (formatLabels.contains(format)) {
      result.append(formatLabels.value(format));
    } else {
      auto formatString = QString::fromLatin1(format);
      result.append(QStringLiteral("%1 file (*.%2)")
                        .arg(formatString.toUpper(), formatString));
    }
  }

  result.removeDuplicates();
  result.append(QStringLiteral("All files (*)"));
  return result;
}

int main(int argc, char* argv[]) {
#ifdef CHAOSKIT_ENABLE_UI_INSPECT
  // Capture raw CLI arguments before QGuiApplication strips Qt flags such as
  // -qmljsdebugger=...
  QStringList rawArguments;
  rawArguments.reserve(argc);
  for (int i = 0; i < argc; ++i) {
    rawArguments.append(QString::fromLocal8Bit(argv[i]));
  }
#endif

  QGuiApplication app(argc, argv);

  QIcon appIcon;
  for (const int size : {16, 32, 48, 64, 128, 256}) {
    appIcon.addFile(QStringLiteral(":/app-icon/%1.png").arg(size),
                    QSize(size, size));
  }
  app.setWindowIcon(appIcon);

  // Register types
  qRegisterMetaType<ColorMap*>();

  // Set up color maps
  auto* colorMapRegistry = new ColorMapRegistry(&app);

  // Set up the project
  auto project = chaoskit::ui::createStartupProject();

  // Setup the model layer
  auto* modelFactory = new ModelFactory();
  auto* projectModel = modelFactory->createProjectModel(nullptr);
  projectModel->colorMap()->setColorMapRegistry(colorMapRegistry);
  projectModel->setProto(project.release());

  // Set up fonts
  {
    QDirIterator it(":/fonts", {"*.otf", "*.ttf"}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      QFontDatabase::addApplicationFont(it.next());
    }
  }

  QQuickStyle::setStyle(QStringLiteral("ChaosKit"));
  // The implementation only registers types and doesn't use the argument.
  registerQtQmlTricksSmartDataModel(nullptr);

  QQmlApplicationEngine engine;
  engine.addImageProvider(QStringLiteral("formula"),
                          new FormulaPreviewProvider);
  engine.addImageProvider(QStringLiteral("colormap"),
                          new ColorMapPreviewProvider(colorMapRegistry));

  const auto exportFormats = createExportFormatList();
  const QRegularExpression pngRx(QStringLiteral(".*\\.png.*"));
  int defaultExportFormat = exportFormats.indexOf(pngRx);
  if (defaultExportFormat < 0) {
    defaultExportFormat = exportFormats.size() - 1;
  }

  QQmlContext* rootContext = engine.rootContext();
  rootContext->setContextProperty(QStringLiteral("defaultExportFormat"),
                                  defaultExportFormat);
  rootContext->setContextProperty(QStringLiteral("exportFormats"),
                                  exportFormats);
  rootContext->setContextProperty(QStringLiteral("formulaList"),
                                  createFormulaList());
  rootContext->setContextProperty(
      QStringLiteral("monospaceFont"),
      QFontDatabase::systemFont(QFontDatabase::FixedFont));
  rootContext->setContextProperty(QStringLiteral("projectModel"), projectModel);

  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
      []() { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

  engine.loadFromModule(QStringLiteral("ChaosKit.Forms"),
                        QStringLiteral("MainWindow"));

#ifdef CHAOSKIT_ENABLE_UI_INSPECT
  std::unique_ptr<chaoskit::ui::DebugInspector> debugInspector;
  if (chaoskit::ui::DebugInspector::shouldEnable(rawArguments)) {
    debugInspector =
        std::make_unique<chaoskit::ui::DebugInspector>(&engine, projectModel);
    debugInspector->start(
        chaoskit::ui::DebugInspector::resolveSocketName(rawArguments));
  }
#endif

  return QGuiApplication::exec();
}
