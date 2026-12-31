#include "recording_export.hpp"
#include <QDebug>
#include <string_view>
#include "studio_backend.hpp"

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

int main(int argc, char* argv[]) {
  if (argc==3 && std::string_view(argv[1])=="--recover-wav") {
    QCoreApplication helper(argc,argv);
    QString error;
    auto destination=djfila::exportWavCopy(helper.arguments().at(2),false,error);
    if (destination.isEmpty()) { qWarning().noquote()<<error; return 1; }
    qInfo().noquote()<<destination;
    return 0;
  }
  QGuiApplication app(argc, argv);
  // Preserve applicationName("DjFila") so existing SQLite catalog & QSettings migrate seamlessly.
  QGuiApplication::setApplicationName(QStringLiteral("DjFila"));
  QGuiApplication::setApplicationDisplayName(QStringLiteral("PHANTOM"));
  QGuiApplication::setApplicationVersion(QStringLiteral("0.7.0"));
  QQuickStyle::setStyle(QStringLiteral("Basic"));

  djfila::StudioBackend studio;
  QQmlApplicationEngine engine;
  engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
  // Load self-contained embedded Qt resources first (zero dependency on build directories).
  const bool hasQrc = QFile::exists(QStringLiteral(":/phantom/AppRoot.qml"));
  auto stage = QDir(QCoreApplication::applicationDirPath()).filePath("qml_stage");
  if (!QFile::exists(QDir(stage).filePath("AppRoot.qml"))) stage = QStringLiteral(DJFILA_QML_STAGE_DIR);
  const QString iconPath = hasQrc
      ? QStringLiteral(":/phantom/assets/Phantom_App_Icon.png")
      : QDir(stage).filePath("assets/Phantom_App_Icon.png");
  if (QFile::exists(iconPath)) app.setWindowIcon(QIcon(iconPath));
  engine.addImportPath(hasQrc ? QStringLiteral("qrc:/phantom") : stage);
  const QUrl entry = hasQrc
      ? QUrl(QStringLiteral("qrc:/phantom/AppRoot.qml"))
      : QUrl::fromLocalFile(QDir(stage).filePath("AppRoot.qml"));
  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
      []() { QCoreApplication::exit(-1); },
      Qt::QueuedConnection);
  engine.load(entry);
  if (engine.rootObjects().isEmpty()) return -1;
#ifndef Q_OS_ANDROID
  studio.configure(-1,256);
#endif
  // Android targetSdk 35 requires top-app audio focus. Configure the
  // physical sink lazily on an actual foreground playback request.
  if (app.arguments().contains("--check-startup")) return 0;
  return app.exec();
}
