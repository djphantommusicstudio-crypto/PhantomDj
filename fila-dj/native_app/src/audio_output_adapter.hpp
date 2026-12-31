#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace djfila {

// Keep all DSP, track positions and recordings in the engine's fixed 48 kHz
// float domain. This adapter is solely the negotiated device transport format.
enum class DevicePcm { UInt8, Int16, Int32, Float32 };

class AudioOutputAdapter {
public:
  static constexpr int kEngineRate = 48000;
  static constexpr int kMaxChannels = 8;
  static constexpr int kMaxBlock = 512;

  // Control thread only, before opening the sink. All scratch and filter
  // coefficients are allocated here, never during audio rendering.
  bool configure(int outputRate, int engineChannels, int outputChannels,
                 DevicePcm sample, int sourceBlock) {
    if (outputRate < 8000 || outputRate > 384000 ||
        engineChannels < 2 || engineChannels > kMaxChannels ||
        (outputChannels != engineChannels && !(outputChannels == 1 && engineChannels == 2)))
      return false;
    rate_ = outputRate;
    sourceChannels_ = engineChannels;
    channels_ = outputChannels;
    sample_ = sample;
    block_ = std::clamp(sourceBlock, 1, kMaxBlock);
    center_ = 0;
    phase_ = 0;
    nextSource_ = 0;
    bufferedFrames_ = 0;
    sourceOffset_ = 0;
    history_.fill(0.0f);
    filters_.clear();
    if (rate_ != kEngineRate) {
      // Band-limited fractional-delay resampler; symmetric 32-tap Blackman
      // window, with a reduced cutoff when downsampling. ~0.33 ms lookahead.
      filters_.resize(kPhases * kTaps);
      constexpr double pi = 3.14159265358979323846;
      const double cutoff = 0.94 * std::min(1.0, static_cast<double>(rate_) / kEngineRate);
      for (int p = 0; p < kPhases; ++p) {
        double sum = 0;
        const double frac = static_cast<double>(p) / kPhases;
        for (int t = 0; t < kTaps; ++t) {
          const double x = (t - kHalf + 1) - frac;
          const double w = 0.42 + 0.5 * std::cos(pi * x / kHalf) +
                           0.08 * std::cos(2.0 * pi * x / kHalf);
          const double sinc = std::abs(x) < 1e-12 ? cutoff :
                              std::sin(pi * cutoff * x) / (pi * x);
          const double coeff = std::abs(x) < kHalf ? w * sinc : 0;
          filters_[p * kTaps + t] = static_cast<float>(coeff);
          sum += coeff;
        }
        for (int t = 0; t < kTaps; ++t)
          filters_[p * kTaps + t] /= static_cast<float>(sum);
      }
    }
    return true;
  }

  int rate() const noexcept { return rate_; }
  int channels() const noexcept { return channels_; }
  int bytesPerSample() const noexcept {
    return sample_ == DevicePcm::UInt8 ? 1 : sample_ == DevicePcm::Int16 ? 2 : 4;
  }
  int frameBytes() const noexcept { return channels_ * bytesPerSample(); }
  void silence(char* data, std::size_t frames) const noexcept {
    std::memset(data, sample_ == DevicePcm::UInt8 ? 128 : 0, frames * frameBytes());
  }

  template<class Source>
  void render(char* out, std::size_t frames, Source&& source) noexcept {
    if (rate_ == kEngineRate) {
      while (frames) {
        const auto n = std::min(frames, static_cast<std::size_t>(block_));
        source(scratch_.data(), n);
        for (std::size_t i = 0; i < n; ++i)
          encodeFrame(out + i * frameBytes(), scratch_.data() + i * sourceChannels_);
        out += n * frameBytes();
        frames -= n;
      }
      return;
    }
    // Source frames are rendered in bounded blocks and consumed in order.
    // The phase accumulator survives arbitrary sized device callbacks without
    // cumulative floating-point drift or a discontinuity at block boundaries.
    for (std::size_t i = 0; i < frames; ++i) {
      const auto needed = center_ + kHalf;
      while (nextSource_ <= needed) {
        if (sourceOffset_ == bufferedFrames_) {
          const auto lastNeeded = center_ + static_cast<std::int64_t>(
              (phase_ + (frames-i-1) * static_cast<std::int64_t>(kEngineRate)) / rate_) + kHalf;
          bufferedFrames_ = static_cast<std::size_t>(std::clamp<std::int64_t>(
              lastNeeded-nextSource_+1, 1, block_));
          source(scratch_.data(), bufferedFrames_);
          sourceOffset_ = 0;
        }
        auto* dst = history_.data() + (nextSource_ % kHistory) * kMaxChannels;
        const auto* src = scratch_.data() + sourceOffset_++ * sourceChannels_;
        std::copy_n(src, sourceChannels_, dst);
        ++nextSource_;
      }
      const int p = static_cast<int>(phase_ * kPhases / rate_);
      const float* coeffs = filters_.data() + p * kTaps;
      std::array<float, kMaxChannels> y{};
      for (int t = 0; t < kTaps; ++t) {
        const auto index = center_ + t - kHalf + 1;
        if (index < 0) continue; // zero initial history
        const auto* src = history_.data() + (index % kHistory) * kMaxChannels;
        for (int ch = 0; ch < sourceChannels_; ++ch) y[ch] += src[ch] * coeffs[t];
      }
      encodeFrame(out + i * frameBytes(), y.data());
      phase_ += kEngineRate;
      center_ += phase_ / rate_;
      phase_ %= rate_;
    }
  }
private:
  void encodeFrame(char* dest, const float* samples) const noexcept {
    for (int ch = 0; ch < channels_; ++ch) {
      float x = channels_ == 1 ? (samples[0] + samples[1]) * 0.5f : samples[ch];
      x = std::isfinite(x) ? std::clamp(x, -1.f, 1.f) : 0.f;
      switch (sample_) {
        case DevicePcm::UInt8: {
          auto u = static_cast<std::uint8_t>(std::clamp(std::lround(x * 128.f) + 128L, 0L, 255L));
          std::memcpy(dest + ch, &u, sizeof(u)); break;
        }
        case DevicePcm::Int16: {
          auto v = static_cast<std::int16_t>(std::clamp(std::lround(x * 32768.f), -32768L, 32767L));
          std::memcpy(dest + ch*2, &v, sizeof(v)); break;
        }
        case DevicePcm::Int32: {
          auto v = static_cast<std::int32_t>(std::clamp<std::int64_t>(
              std::llround(static_cast<double>(x) * 2147483648.0), -2147483648LL, 2147483647LL));
          std::memcpy(dest + ch*4, &v, sizeof(v)); break;
        }
        case DevicePcm::Float32:
          std::memcpy(dest + ch*4, &x, sizeof(x)); break;
      }
    }
  }

  static constexpr int kTaps = 32, kHalf = kTaps/2, kHistory = 64, kPhases = 256;
  int rate_{kEngineRate}, sourceChannels_{2}, channels_{2}, block_{256};
  DevicePcm sample_{DevicePcm::Float32};
  std::int64_t center_{}, phase_{}, nextSource_{};
  std::size_t bufferedFrames_{}, sourceOffset_{};
  std::array<float, kMaxBlock*kMaxChannels> scratch_{};
  std::array<float, kHistory*kMaxChannels> history_{};
  std::vector<float> filters_;
};

} // namespace djfila
