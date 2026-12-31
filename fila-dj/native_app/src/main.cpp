#include "recording_export.hpp"
#include "startup_trace.hpp"
#include <QDebug>
#include <string_view>
#include "studio_backend.hpp"

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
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
  // Qt can emit plugin-unload messages from DLL static destructors after
  // main returns. Restore the prior handler before the executable's CRT
  // teardown; the trace handler uses std::ofstream/locale and is no longer
  // safe once that teardown begins (Windows CDB verified this crash path).
  struct ScopedStartupMessageHandler {
    const bool enabled = std::getenv("PHANTOM_STARTUP_TRACE") != nullptr;
    QtMessageHandler previous = nullptr;
    ScopedStartupMessageHandler() {
      if (enabled) previous = qInstallMessageHandler(
          [](QtMsgType, const QMessageLogContext&, const QString& text) {
            const auto bytes = text.toUtf8();
            phantomStartupTrace(bytes.constData());
          });
    }
    ~ScopedStartupMessageHandler() {
      if (enabled) qInstallMessageHandler(previous);
    }
  } traceHandler; // Declared before app: restored after all local teardown.
  phantomStartupTrace("main: before QGuiApplication");
  PhantomStartupTraceEnd appEnd{"main: QGuiApplication destroyed"};
  QGuiApplication app(argc, argv);
  phantomStartupTrace("main: QGuiApplication initialized");
  // Preserve applicationName("DjFila") so existing SQLite catalog & QSettings migrate seamlessly.
  QGuiApplication::setApplicationName(QStringLiteral("DjFila"));
  QGuiApplication::setApplicationDisplayName(QStringLiteral("PHANTOM"));
  QGuiApplication::setApplicationVersion(QStringLiteral("0.7.0"));
  QQuickStyle::setStyle(QStringLiteral("Basic"));

  const bool startupCheck=app.arguments().contains("--check-startup");
  const QString recoveryDir=QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  djfila::SessionRecovery recovery(QDir(recoveryDir).filePath("recovery"));
  if (!startupCheck && !recoveryDir.isEmpty()) recovery.begin();
  const int result=[&] {
  phantomStartupTrace("main: constructing StudioBackend");
  PhantomStartupTraceEnd studioEnd{"main: StudioBackend destroyed"};
  djfila::StudioBackend studio;
  if (!startupCheck && !recoveryDir.isEmpty()) studio.attachRecovery(&recovery);
  phantomStartupTrace("main: StudioBackend constructed");
  PhantomStartupTraceEnd qmlEnd{"main: QQmlApplicationEngine destroyed"};
  QQmlApplicationEngine engine;
  phantomStartupTrace("main: QML engine constructed");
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
  phantomStartupTrace("main: loading QML entry");
  engine.load(entry);
  phantomStartupTrace("main: QML entry returned");
  if (engine.rootObjects().isEmpty()) return -1;
#ifndef Q_OS_ANDROID
  phantomStartupTrace("main: configuring default audio output");
  studio.configure(-1,256);
  phantomStartupTrace("main: audio configure returned");
#endif
  // Android targetSdk 35 requires top-app audio focus. Configure the
  // physical sink lazily on an actual foreground playback request.
  if (startupCheck) {
    phantomStartupTrace("main: startup check completed; destroying application objects");
    return 0;
  }
  return app.exec();
  }();
  // Do not mark clean at aboutToQuit: QML and native backend teardown can
  // still fail. An unresolved checkpoint is never marked clean or replaced.
  if (!startupCheck && result==0 && !recoveryDir.isEmpty()) recovery.markClean();
  return result;
}
