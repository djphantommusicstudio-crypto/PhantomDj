#include "android_saf.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QVariantMap>
#include <QGuiApplication>
#include <QWindow>
#include <QtMath>
#include <QStandardPaths>
#include <QUrl>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

namespace djfila {

namespace {

QString inferExtension(const QString& nameOrUri) {
  const QString lower = nameOrUri.toLower();
  for (const char* ext : {".flac", ".wav", ".mp3", ".m4a", ".aac", ".ogg", ".opus", ".aiff", ".aif"}) {
    if (lower.endsWith(QLatin1String(ext))) return QString::fromLatin1(ext);
  }
  return QStringLiteral(".audio");
}

} // namespace

QString resolveMediaSourcePath(const QString& uriOrPath, QString& displayNameOut, QString& errorOut) {
  displayNameOut.clear();
  errorOut.clear();
  if (uriOrPath.trimmed().isEmpty()) {
    errorOut = QStringLiteral("Empty media path");
    return {};
  }

  // Standard file:// URI or filesystem path
  if (!uriOrPath.startsWith(QLatin1String("content://"))) {
    const QString local = uriOrPath.startsWith(QLatin1String("file://"))
                            ? QUrl(uriOrPath).toLocalFile()
                            : uriOrPath;
    const QFileInfo fi(local);
    if (!fi.isFile()) {
      errorOut = QStringLiteral("Local file unavailable: %1").arg(local);
      return {};
    }
    displayNameOut = fi.fileName();
    return fi.canonicalFilePath();
  }

#ifndef Q_OS_ANDROID
  errorOut = QStringLiteral("Android document URI is unavailable on this platform.");
  return {};
#else
  // Keep a durable private import rather than a cache entry Android can evict.
  // A valid completed copy remains usable after the transient SAF grant expires.
  // Serialize duplicate imports so two decks cannot race on the same destination.
  static QMutex importMutex;
  const QMutexLocker locker(&importMutex);
  QString friendlyName;
  const QJniObject jUri = QJniObject::fromString(uriOrPath);
  const QJniObject jName = QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge",
      "queryDisplayName",
      "(Ljava/lang/String;)Ljava/lang/String;",
      jUri.object<jstring>());
  if (jName.isValid()) friendlyName = jName.toString();
  if (friendlyName.isEmpty()) friendlyName = QUrl(uriOrPath).fileName();
  if (friendlyName.isEmpty()) friendlyName = QStringLiteral("Android_Track");
  displayNameOut = friendlyName;

  const QByteArray key = QCryptographicHash::hash(uriOrPath.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
  const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  if (dataDir.isEmpty()) {
    errorOut = QStringLiteral("PHANTOM private import storage unavailable.");
    return {};
  }
  const QString importDir = QDir(dataDir).filePath(QStringLiteral("imported-audio"));
  if (!QDir().mkpath(importDir)) {
    errorOut = QStringLiteral("Cannot create PHANTOM private import storage.");
    return {};
  }
  // The document URI is the import identity, even if its provider later
  // changes the display name or the grant expires.
  const QDir imports(importDir);
  for (const char* ext:{".flac",".wav",".mp3",".m4a",".aac",".ogg",".opus",".aiff",".aif",".audio"}) {
    const QFileInfo existing(imports.filePath(QString::fromLatin1(key)+QString::fromLatin1(ext)));
    if (existing.isFile() && existing.size()>0) return existing.absoluteFilePath();
  }
  const QString outPath = imports.filePath(QString::fromLatin1(key) + inferExtension(friendlyName));

  // Bounded 64 KiB streaming copy (never allocates full track buffer in RAM; capped at 512 MiB).
  QFile src(uriOrPath);
  if (!src.open(QIODevice::ReadOnly)) {
    errorOut = QStringLiteral("Unable to open Android SAF content URI: %1").arg(uriOrPath);
    return {};
  }
  QSaveFile dst(outPath);
  dst.setDirectWriteFallback(false);
  if (!dst.open(QIODevice::WriteOnly)) {
    errorOut = QStringLiteral("Unable to prepare bounded private import.");
    return {};
  }
  constexpr qint64 kMaxBytes = 512LL * 1024LL * 1024LL;
  char buf[65536];
  qint64 total = 0;
  while (true) {
    const qint64 n = src.read(buf, sizeof(buf));
    if (n < 0) {
      dst.cancelWriting();
      errorOut = QStringLiteral("Read error from Android SAF URI.");
      return {};
    }
    if (n == 0) break;
    total += n;
    if (total > kMaxBytes) {
      dst.cancelWriting();
      errorOut = QStringLiteral("SAF file exceeds 512 MiB import limit.");
      return {};
    }
    if (dst.write(buf, n) != n) {
      dst.cancelWriting();
      errorOut = QStringLiteral("Insufficient private storage for SAF import.");
      return {};
    }
  }
  if (total == 0) {
    dst.cancelWriting();
    errorOut = QStringLiteral("Selected audio document is empty.");
    return {};
  }
  if (!dst.commit()) {
    errorOut = QStringLiteral("Failed to finalize SAF import.");
    return {};
  }
  return outPath;
#endif
}

bool PlatformAudioSession::requestAudioFocus() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>(
      "org/filadj/studio/PhantomBridge", "requestAudioFocus", "()Z");
#else
  return true;
#endif
}

QString PlatformAudioSession::preferredMediaOutputId() {
#ifdef Q_OS_ANDROID
  const auto id=QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge","preferredMediaOutputId","()Ljava/lang/String;");
  return id.isValid() ? id.toString() : QString();
#else
  return {};
#endif
}

QString PlatformAudioSession::lastAudioFocusError() {
#ifdef Q_OS_ANDROID
  const auto detail=QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge","lastAudioFocusError","()Ljava/lang/String;");
  if (!detail.isValid()) return QStringLiteral("Android audio bridge unavailable.");
  return detail.toString();
#else
  return {};
#endif
}

void PlatformAudioSession::abandonAudioFocus() {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>(
      "org/filadj/studio/PhantomBridge", "abandonAudioFocus", "()V");
#endif
}

void PlatformAudioSession::setKeepScreenOn(bool on) {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>(
      "org/filadj/studio/PhantomBridge", "setKeepScreenOn", "(Z)V", static_cast<jboolean>(on));
#else
  Q_UNUSED(on);
#endif
}

int PlatformAudioSession::takeInterruptionEvents() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jint>(
      "org/filadj/studio/PhantomBridge", "takeInterruptionEvents", "()I");
#else
  return 0;
#endif
}

QVariantMap PlatformAudioSession::windowInsets() {
  QVariantMap result{{"left", 0}, {"top", 0}, {"right", 0}, {"bottom", 0}};
#ifdef Q_OS_ANDROID
  // Java reads Android WindowInsets on its UI thread; returned values are physical px.
  const auto insets = QJniObject::callStaticMethod<jlong>(
      "org/filadj/studio/PhantomBridge", "windowInsets", "()J");
  const auto packed = static_cast<quint64>(insets);
  const auto windows = QGuiApplication::topLevelWindows();
  const QWindow* firstWindow = windows.isEmpty() ? nullptr : windows.first();
  const qreal dpr = firstWindow ? qMax(qreal(1.0), firstWindow->devicePixelRatio()) : 1.0;
  result["left"] = qCeil(qreal((packed >> 48) & 0xffff) / dpr);
  result["top"] = qCeil(qreal((packed >> 32) & 0xffff) / dpr);
  result["right"] = qCeil(qreal((packed >> 16) & 0xffff) / dpr);
  result["bottom"] = qCeil(qreal(packed & 0xffff) / dpr);
#endif
  return result;
}

QString PlatformAudioSession::previousExitReason(qint64 pid,qint64 started) {
#ifdef Q_OS_ANDROID
  if (pid<=0 || pid>2147483647 || started<=0) return {};
  const auto reason=QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge","previousExitReason","(IJ)Ljava/lang/String;",
      static_cast<jint>(pid),static_cast<jlong>(started));
  return reason.isValid() ? reason.toString() : QString();
#else
  Q_UNUSED(pid);
  Q_UNUSED(started);
  return {};
#endif
}

bool PlatformAudioSession::beginBackgroundPlayback() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>("org/filadj/studio/PlaybackService", "begin", "()Z");
#else
  return false;
#endif
}
bool PlatformAudioSession::backgroundPlaybackActive() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>("org/filadj/studio/PlaybackService", "isActive", "()Z");
#else
  return false;
#endif
}
bool PlatformAudioSession::takePlaybackStopRequest() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>("org/filadj/studio/PlaybackService", "takeStopRequest", "()Z");
#else
  return false;
#endif
}
void PlatformAudioSession::endBackgroundPlayback() {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>("org/filadj/studio/PlaybackService", "end", "()V");
#endif
}

QString PlatformAudioSession::previousAnrSummary() {
#ifdef Q_OS_ANDROID
  const auto summary=QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge","previousAnrSummary","()Ljava/lang/String;");
  return summary.isValid() ? summary.toString() : QString();
#else
  return {};
#endif
}

bool PlatformAudioSession::isAndroidPlatform() noexcept {
#ifdef Q_OS_ANDROID
  return true;
#else
  return false;
#endif
}

} // namespace djfila
