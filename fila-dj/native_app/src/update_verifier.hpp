#pragma once

#include <QString>
#include <QVariantMap>

#include <array>
#include <cstdint>

namespace djfila {

// Offline-capable native APK/release update verifier using OpenSSL 3.5 SHA-256 & Ed25519.
// Supports local LAN/file/folder APK updates with atomic newest-two-build staging.
// Zero cloud dependency, zero private keys stored in app binaries.
struct VerifiedUpdateInfo {
  bool valid{false};
  QString applicationId;
  QString versionName;
  int versionCode{0};
  QString sha256Hex;
  qint64 fileSize{0};
  QString localApkPath;
  QString error;
};

class UpdateVerifier {
public:
  // Verify a local APK file against an Ed25519-signed JSON manifest and expected SHA-256.
  static VerifiedUpdateInfo verifySignedManifestAndApk(
      const QByteArray& manifestJson,
      const QByteArray& ed25519SigBytes,
      const std::array<std::uint8_t, 32>& trustedReleasePubKey,
      const QString& localApkPath,
      const QString& expectedAppId = QStringLiteral("org.filadj.studio"),
      int currentVersionCode = 109);

  // Compute exact SHA-256 hex of a local file in bounded 64 KiB chunks.
  static QString sha256FileHex(const QString& filePath, qint64* sizeOut = nullptr);

  // Atomically stage a verified APK into stagingDir and retain only the newest two builds.
  static QString stageNewestTwoAtomic(const QString& verifiedApkPath,
                                      const QString& stagingDir,
                                      int versionCode,
                                      QString& errorOut);

  // Trigger Android ACTION_VIEW FileProvider installer (no-op returning false on desktop).
  static bool launchAndroidInstaller(const QString& verifiedApkPath);
};

} // namespace djfila
