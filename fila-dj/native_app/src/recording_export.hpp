#pragma once
#include <QString>

namespace djfila {
// Platform-appropriate default recording location (app-private on Android).
QString recordingStorageDirectory();
// Only the fixed 44-byte stereo layout produced by MultitrackWavRecorder.
QString exportWavCopy(const QString& path,bool normalize,QString& error);
}
