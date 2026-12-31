#pragma once

#include <QString>
#include <QVariantMap>

namespace djfila {

// Resolves local paths or Android Storage Access Framework content:// URIs into
// a readable local path using bounded 64 KiB streaming copies (never loading whole
// tracks into RAM). Preserves canonical local paths untouched on desktop OSes.
QString resolveMediaSourcePath(const QString& uriOrPath, QString& displayNameOut, QString& errorOut);

// Platform AudioFocus / noisy-headphone unplug / keep-screen-on bridge.
// Uses Android JNI (org.filadj.studio.PhantomBridge) on Android and clean no-ops on desktop.
class PlatformAudioSession {
public:
  static bool requestAudioFocus();
  static QString preferredMediaOutputId();
  static QString lastAudioFocusError();
  static void abandonAudioFocus();
  static void setKeepScreenOn(bool on);
  static int takeInterruptionEvents();
  static QVariantMap windowInsets();
  static QString previousExitReason(qint64 pid,qint64 started);
  static bool beginBackgroundPlayback();
  static bool backgroundPlaybackActive();
  static bool takePlaybackStopRequest();
  static void endBackgroundPlayback();
  static QString previousAnrSummary();
  static bool isAndroidPlatform() noexcept;
};

} // namespace djfila
