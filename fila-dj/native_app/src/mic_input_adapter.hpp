#pragma once

#include <QAudioFormat>
#include <QByteArray>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace djfila {

// Converts native-interleaved microphone PCM to the engine's 48 kHz mono
// stream. Preserve fractional sample position and incomplete input frames
// between readyRead callbacks; no discontinuities due solely to chunking.
class MicInputAdapter {
public:
  explicit MicInputAdapter(const QAudioFormat& format) : format_(format) {}
  std::vector<float> consume(const QByteArray& bytes) {
    pending_.append(bytes);
    std::vector<float> output;
    const int frameBytes=format_.bytesPerFrame();
    const int rate=format_.sampleRate();
    if (!format_.isValid() || frameBytes<=0 || rate<8000 || rate>192000) {
      pending_.clear(); return output;
    }
    const auto frames=pending_.size()/frameBytes;
    output.reserve(static_cast<size_t>(frames)*48000/rate+2);
    for (qsizetype i=0;i<frames;++i) {
      // Use the first input channel only. Never mix an unrelated hardware
      // input into a live microphone route implicitly.
      float sample=format_.normalizedSampleValue(pending_.constData()+i*frameBytes);
      sample=std::isfinite(sample) ? std::clamp(sample,-1.0f,1.0f) : 0.0f;
      if (!started_) {
        started_=true;
        previousSample_=sample;
        output.push_back(sample);
        nextOutputTick_=rate;
        continue;
      }
      const uint64_t prevTick=inputTick_;
      inputTick_+=48000;
      while (nextOutputTick_<=inputTick_) {
        const float fraction=static_cast<float>(nextOutputTick_-prevTick)/48000.0f;
        output.push_back(previousSample_+(sample-previousSample_)*fraction);
        nextOutputTick_+=rate;
      }
      previousSample_=sample;
    }
    pending_.remove(0,frames*frameBytes);
    return output;
  }
private:
  QAudioFormat format_;
  QByteArray pending_;
  bool started_{false};
  float previousSample_{0.0f};
  uint64_t inputTick_{0},nextOutputTick_{0};
};

} // namespace djfila
