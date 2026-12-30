#pragma once
#include <QFile>
#include <vector>

namespace djfila {
// Bounded reader for mono/stereo RIFF PCM and IEEE float WAV.
class WavReader {
public:
  bool open(const QString& path);
  qint64 outputFrames() const { return (inputFrames_ * 48000 + rate_ - 1) / rate_; }
  int read(qint64 firstFrame, int count, std::vector<float>& output);

private:
  float sample(const uchar* data) const;
  QFile file_;
  qint64 offset_{}, inputFrames_{};
  int rate_{1}, channels_{}, bits_{}, format_{}, alignment_{};
};
}
