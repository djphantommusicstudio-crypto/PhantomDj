#pragma once
#include <QString>

namespace djfila {
// Only the fixed 44-byte stereo layout produced by MultitrackWavRecorder.
QString exportWavCopy(const QString& path,bool normalize,QString& error);
}
