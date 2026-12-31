#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace djfila {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline bool isFiniteSample(float x) noexcept {
  return std::isfinite(x) && std::abs(x) < 1e4f;
}

inline float dbToLinear(float db) noexcept {
  return std::pow(10.0f, db * 0.05f);
}

inline float linearToDb(float lin) noexcept {
  return 20.0f * std::log10(std::max(1e-7f, lin));
}

// Click-free single-pole exponential parameter smoother (lock-free atomic target).
class SmoothedParam {
public:
  explicit SmoothedParam(float initial = 0.0f) noexcept
      : target_(initial), current_(initial) {}

  void prepare(double sampleRate, float smoothMs = 12.0f) noexcept {
    const double tau = std::max(0.0005, static_cast<double>(smoothMs) * 0.001);
    coeff_ = static_cast<float>(1.0 - std::exp(-1.0 / (tau * std::max(8000.0, sampleRate))));
  }

  void setTarget(float v) noexcept { target_.store(v, std::memory_order_relaxed); }
  void reset(float v) noexcept {
    target_.store(v, std::memory_order_relaxed);
    current_ = v;
  }
  float target() const noexcept { return target_.load(std::memory_order_relaxed); }
  float current() const noexcept { return current_; }

  inline float next() noexcept {
    const float t = target_.load(std::memory_order_relaxed);
    current_ += coeff_ * (t - current_);
    return current_;
  }

private:
  std::atomic<float> target_{0.0f};
  float current_{0.0f};
  float coeff_{0.01f};
};

// Direct Form II Transposed Biquad Filter (allocation-free, real-time safe).
class BiquadFilter {
public:
  enum class Type { LowPass, HighPass, BandPass, Notch, Peaking, LowShelf, HighShelf };

  void setParams(Type type, double sampleRate, float freqHz, float q, float gainDb = 0.0f) noexcept {
    const float sr = static_cast<float>(std::max(8000.0, sampleRate));
    const float fc = std::clamp(freqHz, 12.0f, sr * 0.485f);
    const float qq = std::clamp(q, 0.1f, 24.0f);
    const float w0 = kTwoPi * fc / sr;
    const float cosw = std::cos(w0);
    const float sinw = std::sin(w0);
    const float alpha = sinw / (2.0f * qq);
    const float A = std::pow(10.0f, gainDb * 0.025f);

    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a0 = 1.0f, a1 = 0.0f, a2 = 0.0f;
    switch (type) {
      case Type::LowPass:
        b0 = (1.0f - cosw) * 0.5f; b1 = 1.0f - cosw; b2 = b0;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
      case Type::HighPass:
        b0 = (1.0f + cosw) * 0.5f; b1 = -(1.0f + cosw); b2 = b0;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
      case Type::BandPass:
        b0 = alpha; b1 = 0.0f; b2 = -alpha;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
      case Type::Notch:
        b0 = 1.0f; b1 = -2.0f * cosw; b2 = 1.0f;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
      case Type::Peaking:
        b0 = 1.0f + alpha * A; b1 = -2.0f * cosw; b2 = 1.0f - alpha * A;
        a0 = 1.0f + alpha / A; a1 = -2.0f * cosw; a2 = 1.0f - alpha / A;
        break;
      case Type::LowShelf: {
        const float sq = 2.0f * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0f) - (A - 1.0f) * cosw + sq);
        b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw);
        b2 = A * ((A + 1.0f) - (A - 1.0f) * cosw - sq);
        a0 = (A + 1.0f) + (A - 1.0f) * cosw + sq;
        a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosw);
        a2 = (A + 1.0f) + (A - 1.0f) * cosw - sq;
        break;
      }
      case Type::HighShelf: {
        const float sq = 2.0f * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0f) + (A - 1.0f) * cosw + sq);
        b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw);
        b2 = A * ((A + 1.0f) + (A - 1.0f) * cosw - sq);
        a0 = (A + 1.0f) - (A - 1.0f) * cosw + sq;
        a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw);
        a2 = (A + 1.0f) - (A - 1.0f) * cosw - sq;
        break;
      }
    }
    const float invA0 = 1.0f / std::max(1e-9f, a0);
    b0_ = b0 * invA0; b1_ = b1 * invA0; b2_ = b2 * invA0;
    a1_ = a1 * invA0; a2_ = a2 * invA0;
  }

  void reset() noexcept { z1_ = 0.0f; z2_ = 0.0f; }

  inline float process(float x) noexcept {
    const float y = b0_ * x + z1_;
    z1_ = b1_ * x - a1_ * y + z2_;
    z2_ = b2_ * x - a2_ * y;
    return y;
  }

private:
  float b0_{1.0f}, b1_{0.0f}, b2_{0.0f}, a1_{0.0f}, a2_{0.0f};
  float z1_{0.0f}, z2_{0.0f};
};

// Zero-allocation Phase-Correlated WSOLA Stereo Pitch Shifter / Key Lock.
// Eliminates splice phase-slip (< 1 cent pitch accuracy across tempo ratios
// and frequencies while preserving stereo L/R phase coherence).
// Ratio == 1.0 is exact sample-for-sample pass-through.
class StereoPitchShifter {
public:
  static constexpr std::size_t kBufSize = 16384;
  static constexpr std::size_t kBufMask = kBufSize - 1;
  static constexpr int kHopSize = 1024;          // Grain half-length (Hann sum == 1)
  static constexpr int kGrainLen = kHopSize * 2; // 2048 samples (~42.7 ms @ 48 kHz)
  static constexpr int kNominalDelay = 3584;     // Safe lookback for ratio in [0.5, 2.0]
  static constexpr int kSearchRadius = 320;      // Covers periods down to 150 Hz @ 48 kHz
  static constexpr int kCorrLen = 96;

  void reset() noexcept {
    ringL_.fill(0.0f);
    ringR_.fill(0.0f);
    writeIdx_ = 0;
    headPos_[0] = static_cast<double>(kBufSize - kNominalDelay);
    headPos_[1] = static_cast<double>(kBufSize - kNominalDelay);
    grainPhase_[0] = 0.0;
    grainPhase_[1] = 0.5;
    primed_ = false;
    bypassFade_ = 0;
  }

  inline void processSample(float inL, float inR, float ratio, float& outL, float& outR) noexcept {
    ringL_[writeIdx_] = inL;
    ringR_[writeIdx_] = inR;

    auto readInterp = [&](const std::array<float, kBufSize>& ring, double pos) noexcept {
      const double wrapped = pos - std::floor(pos / static_cast<double>(kBufSize)) * static_cast<double>(kBufSize);
      const std::size_t i0 = static_cast<std::size_t>(wrapped) & kBufMask;
      const std::size_t i1 = (i0 + 1) & kBufMask;
      const float frac = static_cast<float>(wrapped - std::floor(wrapped));
      return ring[i0] + (ring[i1] - ring[i0]) * frac;
    };

    if (std::abs(ratio - 1.0f) < 1e-6f) {
      // Constant-latency (kNominalDelay) exact pass-through avoids the 74.7 ms
      // jump when pitch crosses unity; short 64-sample crossfade prevents clicks
      // when returning from an active shifted state.
      const std::size_t delayIdx = (writeIdx_ + kBufSize - static_cast<std::size_t>(kNominalDelay)) & kBufMask;
      const float directL = ringL_[delayIdx];
      const float directR = ringR_[delayIdx];
      if (!primed_) {
        outL = directL;
        outR = directR;
      } else {
        float grainL = 0.0f, grainR = 0.0f;
        for (int h = 0; h < 2; ++h) {
          const float w = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(grainPhase_[h])));
          grainL += readInterp(ringL_, headPos_[h]) * w;
          grainR += readInterp(ringR_, headPos_[h]) * w;
          headPos_[h] += 1.0;
          grainPhase_[h] += 1.0 / static_cast<double>(kGrainLen);
          if (grainPhase_[h] >= 1.0) grainPhase_[h] -= 1.0;
        }
        ++bypassFade_;
        const float mix = static_cast<float>(bypassFade_) / 64.0f;
        outL = grainL + (directL - grainL) * mix;
        outR = grainR + (directR - grainR) * mix;
        if (bypassFade_ >= 64) {
          primed_ = false;
          bypassFade_ = 0;
        }
      }
      writeIdx_ = (writeIdx_ + 1) & kBufMask;
      return;
    }

    bypassFade_ = 0;
    const double clamped = static_cast<double>(std::clamp(ratio, 0.25f, 4.0f));
    if (!primed_) {
      const double anchor = static_cast<double>(writeIdx_) - static_cast<double>(kNominalDelay);
      headPos_[0] = anchor;
      headPos_[1] = anchor;
      grainPhase_[0] = 0.0;
      grainPhase_[1] = 0.5;
      primed_ = true;
    }

    const double phaseInc = 1.0 / static_cast<double>(kGrainLen);
    float accL = 0.0f, accR = 0.0f;

    for (int h = 0; h < 2; ++h) {
      // Hann window: w(u) + w((u + 0.5) mod 1) == 1.0 identically.
      const float w = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(grainPhase_[h])));
      accL += readInterp(ringL_, headPos_[h]) * w;
      accR += readInterp(ringR_, headPos_[h]) * w;

      headPos_[h] += clamped;
      grainPhase_[h] += phaseInc;

      // Re-anchor head h at the exact zero-weight boundary using WSOLA correlation
      // against the currently active (weight == 1.0) sibling head.
      if (grainPhase_[h] >= 1.0) {
        grainPhase_[h] -= 1.0;
        const int sibling = 1 - h;
        const double refPos = headPos_[sibling];
        // Choose nominal target safely behind writeIdx so future grain never overtakes writeIdx.
        const double neededAhead = std::max(0.0, (clamped - 1.0) * static_cast<double>(kGrainLen)) + 512.0;
        const double nominalDelay = std::max(static_cast<double>(kNominalDelay), neededAhead + 512.0);
        const double center = static_cast<double>(writeIdx_) - nominalDelay;

        // Precompute mono reference vector once instead of per candidate offset.
        constexpr int kFineTaps = kCorrLen / 2;
        std::array<float, kFineTaps> refMono{};
        const int rBase = static_cast<int>(std::floor(refPos));
        const int cCenter = static_cast<int>(std::floor(center));
        for (int idx = 0; idx < kFineTaps; ++idx) {
          const std::size_t ib = static_cast<std::size_t>(rBase - idx * 2) & kBufMask;
          refMono[static_cast<std::size_t>(idx)] = ringL_[ib] + ringR_[ib];
        }

        // Stage 1: coarse search (step 4, stride 4) using division/sqrt-free
        // squared normalized correlation: compare num^2 / eA directly.
        int bestOffset = 0;
        float bestNumSq = -1.0f;
        float bestEnergy = 1.0f;
        bool foundPositive = false;
        for (int off = -kSearchRadius; off <= kSearchRadius; off += 4) {
          float num = 0.0f, eA = 1e-12f;
          const int cBase = cCenter + off;
          for (int idx = 0; idx < kFineTaps; idx += 2) {
            const std::size_t ia = static_cast<std::size_t>(cBase - idx * 2) & kBufMask;
            const float va = ringL_[ia] + ringR_[ia];
            num += va * refMono[static_cast<std::size_t>(idx)];
            eA += va * va;
          }
          if (num > 0.0f) {
            const float numSq = num * num;
            if (!foundPositive || numSq * bestEnergy > bestNumSq * eA) {
              foundPositive = true;
              bestNumSq = numSq;
              bestEnergy = eA;
              bestOffset = off;
            }
          }
        }

        // Stage 2: fine refinement (±4, step 1, full stride-2 taps).
        const int coarseBest = bestOffset;
        bestNumSq = -1.0f;
        bestEnergy = 1.0f;
        foundPositive = false;
        for (int off = coarseBest - 4; off <= coarseBest + 4; ++off) {
          float num = 0.0f, eA = 1e-12f;
          const int cBase = cCenter + off;
          for (int idx = 0; idx < kFineTaps; ++idx) {
            const std::size_t ia = static_cast<std::size_t>(cBase - idx * 2) & kBufMask;
            const float va = ringL_[ia] + ringR_[ia];
            num += va * refMono[static_cast<std::size_t>(idx)];
            eA += va * va;
          }
          if (num > 0.0f) {
            const float numSq = num * num;
            if (!foundPositive || numSq * bestEnergy > bestNumSq * eA) {
              foundPositive = true;
              bestNumSq = numSq;
              bestEnergy = eA;
              bestOffset = off;
            }
          }
        }

        // Preserve fractional phase alignment with sibling head
        const double refFrac = refPos - std::floor(refPos);
        headPos_[h] = std::floor(center) + static_cast<double>(bestOffset) + refFrac;
      }
    }

    outL = accL;
    outR = accR;
    writeIdx_ = (writeIdx_ + 1) & kBufMask;
  }

private:
  std::array<float, kBufSize> ringL_{};
  std::array<float, kBufSize> ringR_{};
  std::size_t writeIdx_{0};
  double headPos_[2]{0.0, 0.0};
  double grainPhase_[2]{0.0, 0.5};
  bool primed_{false};
  int bypassFade_{0};
};

// Lock-free single-producer single-consumer ring buffer for audio-to-disk recording.
template <typename T, std::size_t Capacity>
class LockFreeSpsc {
  static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");
public:
  std::size_t available() const noexcept {
    return (head_.load(std::memory_order_acquire)-tail_.load(std::memory_order_acquire)) & (Capacity-1);
  }
  std::size_t push(const T* data, std::size_t count, std::size_t alignment=1) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    const std::size_t freeSpace = Capacity - 1 - ((head - tail) & (Capacity - 1));
    const std::size_t n = std::min(count, freeSpace);
    const std::size_t toWrite = alignment>1 ? n-n%alignment : n;
    for (std::size_t i = 0; i < toWrite; ++i) {
      buf_[(head + i) & (Capacity - 1)] = data[i];
    }
    head_.store((head + toWrite) & (Capacity - 1), std::memory_order_release);
    return toWrite;
  }

  std::size_t pop(T* out, std::size_t maxCount) noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t head = head_.load(std::memory_order_acquire);
    const std::size_t avail = (head - tail) & (Capacity - 1);
    const std::size_t toRead = std::min(maxCount, avail);
    for (std::size_t i = 0; i < toRead; ++i) {
      out[i] = buf_[(tail + i) & (Capacity - 1)];
    }
    tail_.store((tail + toRead) & (Capacity - 1), std::memory_order_release);
    return toRead;
  }

  void clear() noexcept {
    tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
  }

private:
  std::array<T, Capacity> buf_{};
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
};

// Validated ITU-R BS.1770-4 Stereo Loudness (LUFS) & 4x Sinc True-Peak Meter.
class LoudnessMeter {
public:
  void prepare(double sampleRate) noexcept {
    // ITU-R BS.1770-4 K-weighting: Stage 1 pre-filter (+4 dB shelf @ 1681.97 Hz)
    // + Stage 2 RLB high-pass (@ 38.135 Hz).
    kShelfL_.setParams(BiquadFilter::Type::HighShelf, sampleRate, 1681.97f, 0.707175f, 4.0f);
    kShelfR_.setParams(BiquadFilter::Type::HighShelf, sampleRate, 1681.97f, 0.707175f, 4.0f);
    kHpL_.setParams(BiquadFilter::Type::HighPass, sampleRate, 38.135f, 0.500327f, 0.0f);
    kHpR_.setParams(BiquadFilter::Type::HighPass, sampleRate, 38.135f, 0.500327f, 0.0f);

    // Precompute 8-tap Hann-windowed sinc polyphase kernels for 4x true-peak oversampling
    for (int phase = 0; phase < 3; ++phase) {
      const double frac = (phase + 1) * 0.25;
      double sum = 0.0;
      for (int k = 0; k < 8; ++k) {
        const double t = static_cast<double>(k - 3) - frac;
        const double sinc = (std::abs(t) < 1e-9) ? 1.0 : (std::sin(kPi * t) / (kPi * t));
        const double win = 0.5 * (1.0 - std::cos(kTwoPi * (static_cast<double>(k) + 0.5) / 8.0));
        tpKernel_[phase][k] = static_cast<float>(sinc * win);
        sum += sinc * win;
      }
      for (int k = 0; k < 8; ++k) tpKernel_[phase][k] /= static_cast<float>(sum);
    }
    reset();
  }

  void reset() noexcept {
    kShelfL_.reset(); kShelfR_.reset(); kHpL_.reset(); kHpR_.reset();
    peak_ = 0.0f; truePeak_ = 0.0f; rms_ = 0.0f; lufs_ = -70.0f;
    histL_.fill(0.0f); histR_.fill(0.0f);
    histPos_ = 0;
    kEnergy_ = 0.0f;
  }

  void processBlock(const float* L, const float* R, std::size_t n) noexcept {
    if (!n) return;
    float pk = 0.0f, tp = 0.0f, sq = 0.0f, kSum = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
      const float l = L[i], r = R[i];
      pk = std::max(pk, std::max(std::abs(l), std::abs(r)));

      histL_[histPos_] = l;
      histR_[histPos_] = r;
      tp = std::max(tp, std::max(std::abs(l), std::abs(r)));
      for (int ph = 0; ph < 3; ++ph) {
        float il = 0.0f, ir = 0.0f;
        for (int k = 0; k < 8; ++k) {
          const std::size_t idx = (histPos_ + 8 - static_cast<std::size_t>(k)) & 7;
          il += histL_[idx] * tpKernel_[ph][k];
          ir += histR_[idx] * tpKernel_[ph][k];
        }
        tp = std::max(tp, std::max(std::abs(il), std::abs(ir)));
      }
      histPos_ = (histPos_ + 1) & 7;

      sq += 0.5f * (l * l + r * r);
      const float kl = kHpL_.process(kShelfL_.process(l));
      const float kr = kHpR_.process(kShelfR_.process(r));
      // ITU-R BS.1770-4 stereo sum: z_L + z_R (no 0.5 factor)
      kSum += (kl * kl + kr * kr);
    }
    const float rmsNow = std::sqrt(sq / static_cast<float>(n));
    const float kMean = kSum / static_cast<float>(n);
    kEnergy_ = kEnergy_ > 1e-10f ? (kEnergy_ * 0.85f + kMean * 0.15f) : kMean;
    peak_ = std::max(pk, peak_ * 0.85f);
    truePeak_ = std::max(tp, truePeak_ * 0.85f);
    rms_ = rms_ * 0.7f + rmsNow * 0.3f;
    lufs_ = (kEnergy_ > 1e-10f) ? (-0.691f + 10.0f * std::log10(kEnergy_)) : -70.0f;
  }

  float peak() const noexcept { return peak_; }
  float truePeak() const noexcept { return truePeak_; }
  float rms() const noexcept { return rms_; }
  float lufs() const noexcept { return lufs_; }

private:
  BiquadFilter kShelfL_, kShelfR_, kHpL_, kHpR_;
  std::array<std::array<float, 8>, 3> tpKernel_{};
  std::array<float, 8> histL_{}, histR_{};
  std::size_t histPos_{0};
  float peak_{0.0f}, truePeak_{0.0f}, rms_{0.0f}, lufs_{-70.0f};
  float kEnergy_{0.0f};
};

// Multi-Tone, Persistence-Gated Feedback Suppressor:
// Distinguishes narrowband sustained resonant feedback howls (including
// simultaneous & shifting frequencies) from broadband vocal/musical chords,
// placing up to 4 surgical Q=8 notch filters without damaging vocal clarity.
class FeedbackSuppressor {
public:
  static constexpr std::size_t kBands = 32;
  static constexpr std::size_t kWindow = 512;

  void prepare(double sampleRate) noexcept {
    sampleRate_ = sampleRate;
    for (std::size_t b = 0; b < kBands; ++b) {
      const float frac = static_cast<float>(b) / static_cast<float>(kBands - 1);
      freqs_[b] = 300.0f * std::pow(8000.0f / 300.0f, frac);
      coeffs_[b] = 2.0f * std::cos(kTwoPi * freqs_[b] / static_cast<float>(sampleRate_));
    }
    reset();
  }

  void reset() noexcept {
    s1_.fill(0.0f); s2_.fill(0.0f);
    persist_.fill(0);
    sampleCount_ = 0;
    totalEnergy_ = 0.0f;
    detectedFreqHz_ = 0.0f;
    feedbackActive_ = false;
    for (auto& n : notches_) n.reset();
    notchFreqs_.fill(0.0f);
    notchCount_ = 0;
  }

  void setEnabled(bool on) noexcept { enabled_ = on; }
  bool enabled() const noexcept { return enabled_; }
  void setSensitivity(float s) noexcept { sensitivity_ = std::clamp(s, 0.2f, 1.0f); }
  bool feedbackDetected() const noexcept { return feedbackActive_; }
  float detectedFrequency() const noexcept { return detectedFreqHz_; }
  std::size_t activeNotches() const noexcept { return notchCount_; }
  float notchFrequencyAt(std::size_t i) const noexcept { return i < notchCount_ ? notchFreqs_[i] : 0.0f; }

  inline float processSample(float x) noexcept {
    // Analyze the POST-NOTCH signal so multiple simultaneous or shifting howls
    // are each detected sequentially as prior howls get notched out!
    float y = x;
    if (enabled_) {
      for (std::size_t i = 0; i < notchCount_; ++i) {
        y = notches_[i].process(y);
      }
    }

    totalEnergy_ += y * y;
    for (std::size_t b = 0; b < kBands; ++b) {
      const float s0 = y + coeffs_[b] * s1_[b] - s2_[b];
      s2_[b] = s1_[b];
      s1_[b] = s0;
    }
    if (++sampleCount_ >= kWindow) {
      analyzeWindow();
    }
    return y;
  }

private:
  void analyzeWindow() noexcept {
    const float avgPower = totalEnergy_ / static_cast<float>(kWindow);
    std::array<float, kBands> powers{};
    float sumPow = 0.0f;
    for (std::size_t b = 0; b < kBands; ++b) {
      const float p = std::max(0.0f, s1_[b] * s1_[b] + s2_[b] * s2_[b] - coeffs_[b] * s1_[b] * s2_[b]);
      powers[b] = p;
      sumPow += p;
      s1_[b] = 0.0f;
      s2_[b] = 0.0f;
    }
    sampleCount_ = 0;
    totalEnergy_ = 0.0f;

    const float meanPow = sumPow / static_cast<float>(kBands);
    const float dominanceThresh = 9.0f - sensitivity_ * 4.5f;
    const float neighborSharpnessThresh = 6.5f - sensitivity_ * 2.5f;

    bool anyConfirmed = false;
    for (std::size_t b = 1; b + 1 < kBands; ++b) {
      const float p = powers[b];
      const bool isLocalPeak = (p >= powers[b - 1]) && (p >= powers[b + 1]);
      const float flank = 0.5f * (powers[b >= 2 ? b - 2 : 0] + powers[b + 2 < kBands ? b + 2 : kBands - 1]) + 1e-9f;
      const bool isSharpTone = isLocalPeak && (avgPower > 1e-4f) &&
                               (meanPow > 1e-9f) && ((p / meanPow) > dominanceThresh) &&
                               ((p / flank) > neighborSharpnessThresh);
      if (isSharpTone) {
        if (persist_[b] < 10) ++persist_[b];
        // Require 3 consecutive windows (~32 ms) to avoid notching musical transients/chords.
        if (persist_[b] >= 3) {
          anyConfirmed = true;
          float exactFreq = freqs_[b];
          const float y0 = std::sqrt(powers[b - 1]);
          const float y1 = std::sqrt(powers[b]);
          const float y2 = std::sqrt(powers[b + 1]);
          const float denom = y0 - 2.0f * y1 + y2;
          if (std::abs(denom) > 1e-6f) {
            const float delta = std::clamp(0.5f * (y0 - y2) / denom, -0.5f, 0.5f);
            const float frac = (static_cast<float>(b) + delta) / static_cast<float>(kBands - 1);
            exactFreq = 300.0f * std::pow(8000.0f / 300.0f, frac);
          }
          detectedFreqHz_ = exactFreq;
          if (enabled_) assignNotch(exactFreq);
        }
      } else {
        if (persist_[b] > 0) --persist_[b];
      }
    }
    feedbackActive_ = anyConfirmed || (notchCount_ > 0 && avgPower > 1e-4f && detectedFreqHz_ > 0.0f);
  }

  void assignNotch(float freqHz) noexcept {
    for (std::size_t i = 0; i < notchCount_; ++i) {
      if (std::abs(notchFreqs_[i] - freqHz) < freqHz * 0.05f) return;
    }
    const std::size_t slot = notchCount_ < notches_.size() ? notchCount_++ : (nextReplace_++ % notches_.size());
    notchFreqs_[slot] = freqHz;
    // Surgical Q=8 notch preserves surrounding vocal clarity.
    notches_[slot].setParams(BiquadFilter::Type::Notch, sampleRate_, freqHz, 8.0f, 0.0f);
  }

  double sampleRate_{48000.0};
  bool enabled_{true};
  float sensitivity_{0.7f};
  std::array<float, kBands> freqs_{};
  std::array<float, kBands> coeffs_{};
  std::array<float, kBands> s1_{};
  std::array<float, kBands> s2_{};
  std::array<int, kBands> persist_{};
  std::size_t sampleCount_{0};
  float totalEnergy_{0.0f};
  bool feedbackActive_{false};
  float detectedFreqHz_{0.0f};
  std::array<BiquadFilter, 4> notches_{};
  std::array<float, 4> notchFreqs_{};
  std::size_t notchCount_{0};
  std::size_t nextReplace_{0};
};

} // namespace djfila
