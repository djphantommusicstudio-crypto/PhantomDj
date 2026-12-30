#include "android_saf.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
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

  // Android Storage Access Framework content:// URI
  QString friendlyName;
#ifdef Q_OS_ANDROID
  const QJniObject jUri = QJniObject::fromString(uriOrPath);
  const QJniObject jName = QJniObject::callStaticObjectMethod(
      "org/filadj/studio/PhantomBridge",
      "queryDisplayName",
      "(Ljava/lang/String;)Ljava/lang/String;",
      jUri.object<jstring>());
  if (jName.isValid()) friendlyName = jName.toString();
#endif
  if (friendlyName.isEmpty()) friendlyName = QUrl(uriOrPath).fileName();
  if (friendlyName.isEmpty()) friendlyName = QStringLiteral("Android_Track");
  displayNameOut = friendlyName;

  const QByteArray key = QCryptographicHash::hash(uriOrPath.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
  const QString cacheDir = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("phantom_saf"));
  QDir().mkpath(cacheDir);
  const QString outPath = QDir(cacheDir).filePath(QString::fromLatin1(key) + inferExtension(friendlyName));
  if (QFileInfo::exists(outPath) && QFileInfo(outPath).size() > 0) {
    return outPath;
  }

  // Bounded 64 KiB streaming copy (never allocates full track buffer in RAM; capped at 512 MiB).
  QFile src(uriOrPath);
  if (!src.open(QIODevice::ReadOnly)) {
    errorOut = QStringLiteral("Unable to open Android SAF content URI: %1").arg(uriOrPath);
    return {};
  }
  const QString partPath = outPath + QStringLiteral(".part");
  QFile dst(partPath);
  if (!dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    errorOut = QStringLiteral("Unable to prepare bounded SAF cache file.");
    return {};
  }
  constexpr qint64 kMaxBytes = 512LL * 1024LL * 1024LL;
  char buf[65536];
  qint64 total = 0;
  while (true) {
    const qint64 n = src.read(buf, sizeof(buf));
    if (n < 0) {
      dst.close();
      QFile::remove(partPath);
      errorOut = QStringLiteral("Read error from Android SAF URI.");
      return {};
    }
    if (n == 0) break;
    total += n;
    if (total > kMaxBytes) {
      dst.close();
      QFile::remove(partPath);
      errorOut = QStringLiteral("SAF file exceeds 512 MiB bounded cache limit.");
      return {};
    }
    if (dst.write(buf, n) != n) {
      dst.close();
      QFile::remove(partPath);
      errorOut = QStringLiteral("Insufficient cache storage for SAF stream.");
      return {};
    }
  }
  dst.close();
  QFile::remove(outPath);
  if (!QFile::rename(partPath, outPath)) {
    QFile::remove(partPath);
    errorOut = QStringLiteral("Failed to finalize SAF stream file.");
    return {};
  }
  return outPath;
}

bool PlatformAudioSession::requestAudioFocus() {
#ifdef Q_OS_ANDROID
  return QJniObject::callStaticMethod<jboolean>(
      "org/filadj/studio/PhantomBridge", "requestAudioFocus", "()Z");
#else
  return true;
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

bool PlatformAudioSession::isAndroidPlatform() noexcept {
#ifdef Q_OS_ANDROID
  return true;
#else
  return false;
#endif
}

} // namespace djfila
