#include "update_verifier.hpp"
#include "djfila/phantom_link_crypto.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include <algorithm>

namespace djfila {

QString UpdateVerifier::sha256FileHex(const QString& filePath, qint64* sizeOut) {
  QFile f(filePath);
  if (!f.open(QIODevice::ReadOnly)) return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  char buf[65536];
  qint64 total = 0;
  while (true) {
    const qint64 n = f.read(buf, sizeof(buf));
    if (n < 0) return {};
    if (n == 0) break;
    hash.addData(QByteArrayView(buf, n));
    total += n;
  }
  if (sizeOut) *sizeOut = total;
  return QString::fromLatin1(hash.result().toHex());
}

VerifiedUpdateInfo UpdateVerifier::verifySignedManifestAndApk(
    const QByteArray& manifestJson,
    const QByteArray& ed25519SigBytes,
    const std::array<std::uint8_t, 32>& trustedReleasePubKey,
    const QString& localApkPath,
    const QString& expectedAppId,
    int currentVersionCode) {
  VerifiedUpdateInfo out;
  if (ed25519SigBytes.size() != 64) {
    out.error = QStringLiteral("Invalid Ed25519 signature length.");
    return out;
  }
  std::array<std::uint8_t, 64> sig{};
  std::memcpy(sig.data(), ed25519SigBytes.constData(), 64);
  if (!DeviceIdentity::verify(trustedReleasePubKey,
                              reinterpret_cast<const std::uint8_t*>(manifestJson.constData()),
                              static_cast<std::size_t>(manifestJson.size()),
                              sig)) {
    out.error = QStringLiteral("Manifest Ed25519 signature verification failed.");
    return out;
  }

  const auto obj = QJsonDocument::fromJson(manifestJson).object();
  out.applicationId = obj.value(QStringLiteral("applicationId")).toString();
  out.versionName = obj.value(QStringLiteral("versionName")).toString();
  out.versionCode = obj.value(QStringLiteral("versionCode")).toInt(0);
  out.sha256Hex = obj.value(QStringLiteral("sha256")).toString().toLower();
  const qint64 expectedSize = obj.value(QStringLiteral("fileSize")).toVariant().toLongLong();

  if (out.applicationId != expectedAppId) {
    out.error = QStringLiteral("Application ID mismatch: %1 != %2").arg(out.applicationId, expectedAppId);
    return out;
  }
  if (out.versionCode <= currentVersionCode) {
    out.error = QStringLiteral("Update versionCode (%1) is not newer than installed (%2).").arg(out.versionCode).arg(currentVersionCode);
    return out;
  }
  if (out.sha256Hex.size() != 64 || expectedSize <= 0) {
    out.error = QStringLiteral("Manifest missing valid SHA-256 or fileSize.");
    return out;
  }

  qint64 actualSize = 0;
  const QString actualSha = sha256FileHex(localApkPath, &actualSize);
  if (actualSha.isEmpty() || actualSize != expectedSize || actualSha != out.sha256Hex) {
    out.error = QStringLiteral("APK SHA-256 or file size verification failed.");
    return out;
  }

  out.fileSize = actualSize;
  out.localApkPath = QFileInfo(localApkPath).canonicalFilePath();
  out.valid = true;
  return out;
}

QString UpdateVerifier::stageNewestTwoAtomic(const QString& verifiedApkPath,
                                             const QString& stagingDir,
                                             int versionCode,
                                             QString& errorOut) {
  errorOut.clear();
  QDir dir(stagingDir);
  if (!dir.mkpath(QStringLiteral("."))) {
    errorOut = QStringLiteral("Cannot create staging directory.");
    return {};
  }
  QFile src(verifiedApkPath);
  if (!src.open(QIODevice::ReadOnly)) {
    errorOut = QStringLiteral("Cannot read verified APK.");
    return {};
  }

  const QString targetName = QStringLiteral("PHANTOM-build-%1.apk").arg(versionCode, 6, 10, QLatin1Char('0'));
  const QString targetPath = dir.filePath(targetName);
  QSaveFile dst(targetPath);
  if (!dst.open(QIODevice::WriteOnly)) {
    errorOut = QStringLiteral("Cannot open atomic staging target.");
    return {};
  }
  char buf[65536];
  while (true) {
    const qint64 n = src.read(buf, sizeof(buf));
    if (n < 0) { dst.cancelWriting(); errorOut = QStringLiteral("Read error during staging."); return {}; }
    if (n == 0) break;
    if (dst.write(buf, n) != n) { dst.cancelWriting(); errorOut = QStringLiteral("Write error during staging."); return {}; }
  }
  if (!dst.commit()) {
    errorOut = QStringLiteral("Atomic commit failed for staged APK.");
    return {};
  }

  // Retain only the newest two staged builds cleanly.
  auto files = dir.entryInfoList({QStringLiteral("PHANTOM-build-*.apk")}, QDir::Files, QDir::Name | QDir::Reversed);
  for (int i = 2; i < files.size(); ++i) {
    QFile::remove(files[i].absoluteFilePath());
  }
  return targetPath;
}

bool UpdateVerifier::launchAndroidInstaller(const QString& verifiedApkPath) {
#ifdef Q_OS_ANDROID
  const QJniObject jPath = QJniObject::fromString(verifiedApkPath);
  return QJniObject::callStaticMethod<jboolean>(
      "org/filadj/studio/PhantomBridge",
      "installVerifiedApk",
      "(Ljava/lang/String;)Z",
      jPath.object<jstring>());
#else
  Q_UNUSED(verifiedApkPath);
  return false;
#endif
}

} // namespace djfila
