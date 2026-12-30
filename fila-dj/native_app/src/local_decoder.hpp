#pragma once
#include <QString>
#include <QVariantMap>
#include <memory>

namespace djfila {
// File and codec operations belong to the media worker.
class LocalDecoder {
 public:
  LocalDecoder();
  ~LocalDecoder();
  bool open(const QString& file);
  QVariantMap metadata() const;
  // Pull interleaved 48 kHz stereo frames. A negative result signals an error.
  int read(qint64 frame,float* destination,int count);
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
