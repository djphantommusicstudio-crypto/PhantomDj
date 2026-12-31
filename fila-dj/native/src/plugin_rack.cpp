#include "djfila/plugin_rack.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace djfila {

namespace {

inline float softSafetyClamp(float x) noexcept {
  if (std::abs(x) <= 0.96f) return x;
  return std::tanh(x * 0.9f) * 1.05f;
}

// ---------------------------------------------------------------------------
// 1. Vocal EQ (HPF + Low / Presence / Air shelving & peaking)
// ---------------------------------------------------------------------------
class VocalEqPlugin final : public IAudioPlugin {
public:
  VocalEqPlugin() {
    defineParam("hpf", 85.0f);
    defineParam("low", 0.0f);
    defineParam("mid", 2.0f);
    defineParam("high", 2.5f);
  }
  PluginInfo info() const override { return {"vocal_eq", "Vocal EQ", PluginCategory::Vocal, 0, true}; }
  void prepare(double sr, std::size_t) override { sr_ = sr; update(); reset(); }
  void reset() noexcept override {
    hpL_.reset(); hpR_.reset(); loL_.reset(); loR_.reset();
    miL_.reset(); miR_.reset(); hiL_.reset(); hiR_.reset();
  }
  void process(float* L, float* R, std::size_t n) noexcept override {
    if (consumeParamsDirty()) update();
    for (std::size_t i = 0; i < n; ++i) {
      L[i] = softSafetyClamp(hiL_.process(miL_.process(loL_.process(hpL_.process(L[i])))));
      R[i] = softSafetyClamp(hiR_.process(miR_.process(loR_.process(hpR_.process(R[i])))));
    }
  }
private:
  void update() noexcept {
    hpL_.setParams(BiquadFilter::Type::HighPass, sr_, getParam("hpf", 85.0f), 0.707f);
    hpR_.setParams(BiquadFilter::Type::HighPass, sr_, getParam("hpf", 85.0f), 0.707f);
    loL_.setParams(BiquadFilter::Type::LowShelf, sr_, 180.0f, 0.707f, std::clamp(getParam("low", 0.0f), -18.0f, 12.0f));
    loR_.setParams(BiquadFilter::Type::LowShelf, sr_, 180.0f, 0.707f, std::clamp(getParam("low", 0.0f), -18.0f, 12.0f));
    miL_.setParams(BiquadFilter::Type::Peaking, sr_, 2800.0f, 1.1f, std::clamp(getParam("mid", 2.0f), -18.0f, 12.0f));
    miR_.setParams(BiquadFilter::Type::Peaking, sr_, 2800.0f, 1.1f, std::clamp(getParam("mid", 2.0f), -18.0f, 12.0f));
    hiL_.setParams(BiquadFilter::Type::HighShelf, sr_, 7500.0f, 0.707f, std::clamp(getParam("high", 2.5f), -18.0f, 12.0f));
    hiR_.setParams(BiquadFilter::Type::HighShelf, sr_, 7500.0f, 0.707f, std::clamp(getParam("high", 2.5f), -18.0f, 12.0f));
  }
  double sr_{48000.0};
  BiquadFilter hpL_, hpR_, loL_, loR_, miL_, miR_, hiL_, hiR_;
};

// ---------------------------------------------------------------------------
// 2. Noise Gate & Expander
// ---------------------------------------------------------------------------
class DynamicsGatePlugin final : public IAudioPlugin {
public:
  enum class Mode { Gate, Expander };
  explicit DynamicsGatePlugin(Mode m) : mode_(m) {
    defineParam("thresholdDb", -36.0f);
    defineParam("ratio", (m == Mode::Expander) ? 2.5f : 10.0f);
    defineParam("rangeDb", -55.0f);
  }
  PluginInfo info() const override {
    if (mode_ == Mode::Expander) return {"expander", "Expander", PluginCategory::Vocal, 0, true};
    return {"noise_gate", "Noise Gate", PluginCategory::Vocal, 0, true};
  }
  void prepare(double sr, std::size_t) override {
    att_ = std::exp(-1.0f / static_cast<float>(0.003 * sr));
    rel_ = std::exp(-1.0f / static_cast<float>(0.08 * sr));
    reset();
  }
  void reset() noexcept override { env_ = 0.0f; gain_ = 1.0f; }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float thresh = dbToLinear(getParam("thresholdDb", -36.0f));
    const float floorGain = dbToLinear(getParam("rangeDb", -55.0f));
    const float ratio = std::max(1.1f, getParam("ratio", 6.0f));
    for (std::size_t i = 0; i < n; ++i) {
      const float x = std::max(std::abs(L[i]), std::abs(R[i]));
      const float c = x > env_ ? att_ : rel_;
      env_ = x + c * (env_ - x);
      float targetGain = 1.0f;
      if (env_ < thresh) {
        const float underDb = linearToDb(std::max(1e-6f, env_ / std::max(1e-6f, thresh)));
        targetGain = std::max(floorGain, dbToLinear(underDb * (ratio - 1.0f)));
      }
      gain_ += 0.02f * (targetGain - gain_);
      L[i] *= gain_;
      R[i] *= gain_;
    }
  }
private:
  Mode mode_;
  float att_{0.99f}, rel_{0.999f}, env_{0.0f}, gain_{1.0f};
};

// ---------------------------------------------------------------------------
// 3. Real 3-Band Adaptive Spectral Noise Reduction
//    Tracks per-band noise floor (Low < 250 Hz, Mid 250-3200 Hz, High > 3200 Hz)
//    and applies Wiener-style soft suppression per band so broadband hiss & hum
//    are attenuated while preserving vocal formants.
// ---------------------------------------------------------------------------
class NoiseReductionPlugin final : public IAudioPlugin {
public:
  NoiseReductionPlugin() {
    defineParam("thresholdDb", -34.0f);
    defineParam("amount", 0.8f);
  }
  PluginInfo info() const override { return {"noise_reduction", "Noise Reduction", PluginCategory::Vocal, 0, true}; }
  void prepare(double sr, std::size_t) override {
    loL_.setParams(BiquadFilter::Type::LowPass, sr, 250.0f, 0.707f);
    loR_.setParams(BiquadFilter::Type::LowPass, sr, 250.0f, 0.707f);
    hiL_.setParams(BiquadFilter::Type::HighPass, sr, 3200.0f, 0.707f);
    hiR_.setParams(BiquadFilter::Type::HighPass, sr, 3200.0f, 0.707f);
    reset();
  }
  void reset() noexcept override {
    loL_.reset(); loR_.reset(); hiL_.reset(); hiR_.reset();
    env_.fill(0.0f); floor_.fill(0.005f); gain_.fill(1.0f);
  }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float thresh = dbToLinear(getParam("thresholdDb", -34.0f));
    const float amount = std::clamp(getParam("amount", 0.8f), 0.0f, 1.0f);
    const float minGain = 1.0f - amount * 0.9f;

    for (std::size_t i = 0; i < n; ++i) {
      const float lLo = loL_.process(L[i]), rLo = loR_.process(R[i]);
      const float lHi = hiL_.process(L[i]), rHi = hiR_.process(R[i]);
      const float lMd = L[i] - lLo - lHi, rMd = R[i] - rLo - rHi;

      const float bandL[3] = {lLo, lMd, lHi};
      const float bandR[3] = {rLo, rMd, rHi};
      float outL = 0.0f, outR = 0.0f;

      for (int b = 0; b < 3; ++b) {
        const float p = std::max(std::abs(bandL[b]), std::abs(bandR[b]));
        env_[b] = env_[b] * 0.985f + p * 0.015f;
        // Adaptive noise floor drifts down fast, rises very slowly
        if (env_[b] < floor_[b]) floor_[b] = floor_[b] * 0.99f + env_[b] * 0.01f;
        else floor_[b] = std::min(thresh, floor_[b] * 0.9998f + env_[b] * 0.0002f);

        const float noiseEst = std::max(floor_[b], thresh * 0.5f);
        const float snr = env_[b] / std::max(1e-6f, noiseEst);
        // Wiener gain curve: G = max(minGain, 1 - 1 / (snr^2))
        float targetG = snr > 1.0f ? (1.0f - 1.0f / (snr * snr)) : 0.0f;
        targetG = std::max(minGain, std::min(1.0f, targetG));
        gain_[b] += 0.015f * (targetG - gain_[b]);
        outL += bandL[b] * gain_[b];
        outR += bandR[b] * gain_[b];
      }
      L[i] = outL;
      R[i] = outR;
    }
  }
private:
  BiquadFilter loL_, loR_, hiL_, hiR_;
  std::array<float, 3> env_{}, floor_{}, gain_{};
};

// ---------------------------------------------------------------------------
// 4. Compressor / Limiter / AGC
// ---------------------------------------------------------------------------
class CompressorPlugin final : public IAudioPlugin {
public:
  enum class Mode { Compressor, Limiter, Agc };
  explicit CompressorPlugin(Mode m) : mode_(m) {
    if (m == Mode::Limiter) {
      defineParam("thresholdDb", -1.5f); defineParam("ratio", 20.0f); defineParam("makeupDb", 0.0f);
    } else if (m == Mode::Agc) {
      defineParam("thresholdDb", -18.0f); defineParam("ratio", 4.0f); defineParam("makeupDb", 6.0f); defineParam("maxGainDb", 12.0f);
    } else {
      defineParam("thresholdDb", -16.0f); defineParam("ratio", 4.0f); defineParam("makeupDb", 2.0f);
    }
  }
  PluginInfo info() const override {
    if (mode_ == Mode::Limiter) return {"limiter", "Vocal Limiter", PluginCategory::Vocal, 0, true};
    if (mode_ == Mode::Agc) return {"agc", "Auto Gain Control", PluginCategory::Vocal, 0, true};
    return {"compressor", "Vocal Compressor", PluginCategory::Vocal, 0, true};
  }
  void prepare(double sr, std::size_t) override {
    const float attMs = mode_ == Mode::Limiter ? 0.5f : (mode_ == Mode::Agc ? 25.0f : 6.0f);
    const float relMs = mode_ == Mode::Limiter ? 45.0f : (mode_ == Mode::Agc ? 300.0f : 110.0f);
    att_ = std::exp(-1.0f / static_cast<float>(attMs * 0.001 * sr));
    rel_ = std::exp(-1.0f / static_cast<float>(relMs * 0.001 * sr));
    reset();
  }
  void reset() noexcept override { env_ = 0.0f; }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float threshDb = getParam("thresholdDb", -16.0f);
    const float ratio = std::max(1.0f, getParam("ratio", 4.0f));
    const float makeup = dbToLinear(std::clamp(getParam("makeupDb", 0.0f), -12.0f, getParam("maxGainDb", 12.0f)));
    const float ceiling = mode_ == Mode::Limiter ? dbToLinear(threshDb) : 0.98f;

    for (std::size_t i = 0; i < n; ++i) {
      const float x = std::max(std::abs(L[i]), std::abs(R[i]));
      const float c = x > env_ ? att_ : rel_;
      env_ = x + c * (env_ - x);
      const float envDb = linearToDb(env_);
      float grDb = 0.0f;
      if (envDb > threshDb) grDb = (envDb - threshDb) * (1.0f - 1.0f / ratio);
      const float g = dbToLinear(-grDb) * makeup;
      float oL = L[i] * g;
      float oR = R[i] * g;
      if (mode_ == Mode::Limiter) {
        oL = std::clamp(oL, -ceiling, ceiling);
        oR = std::clamp(oR, -ceiling, ceiling);
      } else {
        oL = softSafetyClamp(oL);
        oR = softSafetyClamp(oR);
      }
      L[i] = oL;
      R[i] = oR;
    }
  }
private:
  Mode mode_;
  float att_{0.99f}, rel_{0.999f}, env_{0.0f};
};

// ---------------------------------------------------------------------------
// 5. De-Esser & Vocal Enhancer
// ---------------------------------------------------------------------------
class DeEsserPlugin final : public IAudioPlugin {
public:
  DeEsserPlugin() { defineParam("freq", 6800.0f); defineParam("thresholdDb", -20.0f); defineParam("amount", 0.7f); }
  PluginInfo info() const override { return {"de_esser", "De-Esser", PluginCategory::Vocal, 0, true}; }
  void prepare(double sr, std::size_t) override { sr_ = sr; update(); reset(); }
  void reset() noexcept override { bpL_.reset(); bpR_.reset(); env_ = 0.0f; }
  void process(float* L, float* R, std::size_t n) noexcept override {
    if (consumeParamsDirty()) update();
    const float thresh = dbToLinear(getParam("thresholdDb", -20.0f));
    const float amt = std::clamp(getParam("amount", 0.7f), 0.0f, 1.0f);
    for (std::size_t i = 0; i < n; ++i) {
      const float sL = bpL_.process(L[i]);
      const float sR = bpR_.process(R[i]);
      const float p = std::max(std::abs(sL), std::abs(sR));
      env_ = env_ * 0.96f + p * 0.04f;
      const float reduce = env_ > thresh ? std::min(0.85f, ((env_ - thresh) / std::max(1e-5f, env_)) * amt) : 0.0f;
      L[i] -= sL * reduce;
      R[i] -= sR * reduce;
    }
  }
private:
  void update() noexcept {
    const float f = getParam("freq", 6800.0f);
    bpL_.setParams(BiquadFilter::Type::BandPass, sr_, f, 2.2f);
    bpR_.setParams(BiquadFilter::Type::BandPass, sr_, f, 2.2f);
  }
  double sr_{48000.0};
  BiquadFilter bpL_, bpR_;
  float env_{0.0f};
};

class VocalEnhancerPlugin final : public IAudioPlugin {
public:
  VocalEnhancerPlugin() { defineParam("drive", 0.35f); defineParam("airDb", 3.5f); }
  PluginInfo info() const override { return {"vocal_enhancer", "Vocal Enhancer", PluginCategory::Vocal, 0, true}; }
  void prepare(double sr, std::size_t) override { sr_ = sr; update(); reset(); }
  void reset() noexcept override { airL_.reset(); airR_.reset(); }
  void process(float* L, float* R, std::size_t n) noexcept override {
    if (consumeParamsDirty()) update();
    const float d = std::clamp(getParam("drive", 0.35f), 0.0f, 1.0f);
    for (std::size_t i = 0; i < n; ++i) {
      const float aL = airL_.process(L[i]);
      const float aR = airR_.process(R[i]);
      L[i] = softSafetyClamp(aL * (1.0f - d * 0.25f) + std::tanh(aL * (1.0f + d * 2.0f)) * (d * 0.3f));
      R[i] = softSafetyClamp(aR * (1.0f - d * 0.25f) + std::tanh(aR * (1.0f + d * 2.0f)) * (d * 0.3f));
    }
  }
private:
  void update() noexcept {
    airL_.setParams(BiquadFilter::Type::HighShelf, sr_, 4500.0f, 0.7f, std::clamp(getParam("airDb", 3.5f), -6.0f, 10.0f));
    airR_.setParams(BiquadFilter::Type::HighShelf, sr_, 4500.0f, 0.7f, std::clamp(getParam("airDb", 3.5f), -6.0f, 10.0f));
  }
  double sr_{48000.0};
  BiquadFilter airL_, airR_;
};

// ---------------------------------------------------------------------------
// 6. Schroeder Stereo Reverb (Room / Studio / Hall)
// ---------------------------------------------------------------------------
class ReverbPlugin final : public IAudioPlugin {
public:
  enum class Flavor { Room, Studio, Hall };
  explicit ReverbPlugin(Flavor f) : flavor_(f) {
    defineParam("wet", f == Flavor::Hall ? 0.34f : (f == Flavor::Studio ? 0.24f : 0.18f));
    defineParam("decay", f == Flavor::Hall ? 0.84f : (f == Flavor::Studio ? 0.72f : 0.56f));
  }
  PluginInfo info() const override {
    if (flavor_ == Flavor::Hall) return {"hall_reverb", "Hall Reverb", PluginCategory::Creative, 0, true};
    if (flavor_ == Flavor::Room) return {"room_reverb", "Room Reverb", PluginCategory::Creative, 0, true};
    return {"studio_reverb", "Studio Reverb", PluginCategory::Creative, 0, true};
  }
  void prepare(double sr, std::size_t) override {
    const double scale = (flavor_ == Flavor::Hall ? 1.45 : (flavor_ == Flavor::Room ? 0.65 : 1.0)) * (sr / 48000.0);
    const std::array<std::size_t, 4> baseL = {1557, 1617, 1491, 1422};
    const std::array<std::size_t, 4> baseR = {1580, 1640, 1514, 1445};
    for (std::size_t k = 0; k < 4; ++k) {
      combL_[k].assign(std::max<std::size_t>(64, static_cast<std::size_t>(baseL[k] * scale)), 0.0f);
      combR_[k].assign(std::max<std::size_t>(64, static_cast<std::size_t>(baseR[k] * scale)), 0.0f);
      idxL_[k] = 0; idxR_[k] = 0; dampL_[k] = 0.0f; dampR_[k] = 0.0f;
    }
  }
  void reset() noexcept override {
    for (std::size_t k = 0; k < 4; ++k) {
      std::fill(combL_[k].begin(), combL_[k].end(), 0.0f);
      std::fill(combR_[k].begin(), combR_[k].end(), 0.0f);
      dampL_[k] = 0.0f; dampR_[k] = 0.0f;
    }
  }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float wet = std::clamp(getParam("wet", 0.25f), 0.0f, 1.0f);
    const float fb = std::clamp(getParam("decay", 0.72f), 0.1f, 0.92f);
    const float damp = 0.25f;
    for (std::size_t i = 0; i < n; ++i) {
      const float inL = L[i], inR = R[i];
      float sumL = 0.0f, sumR = 0.0f;
      for (std::size_t k = 0; k < 4; ++k) {
        auto& bL = combL_[k];
        const float yL = bL[idxL_[k]];
        dampL_[k] = yL * (1.0f - damp) + dampL_[k] * damp;
        bL[idxL_[k]] = inL + dampL_[k] * fb;
        if (++idxL_[k] >= bL.size()) idxL_[k] = 0;
        sumL += yL;

        auto& bR = combR_[k];
        const float yR = bR[idxR_[k]];
        dampR_[k] = yR * (1.0f - damp) + dampR_[k] * damp;
        bR[idxR_[k]] = inR + dampR_[k] * fb;
        if (++idxR_[k] >= bR.size()) idxR_[k] = 0;
        sumR += yR;
      }
      L[i] = softSafetyClamp(inL * (1.0f - wet * 0.5f) + sumL * (0.25f * wet));
      R[i] = softSafetyClamp(inR * (1.0f - wet * 0.5f) + sumR * (0.25f * wet));
    }
  }
private:
  Flavor flavor_;
  std::array<std::vector<float>, 4> combL_, combR_;
  std::array<std::size_t, 4> idxL_{}, idxR_{};
  std::array<float, 4> dampL_{}, dampR_{};
};

// ---------------------------------------------------------------------------
// 7. Echo / Tempo-Synchronized Delay / Doubler / Chorus / Flanger
// ---------------------------------------------------------------------------
class DelayModPlugin final : public IAudioPlugin {
public:
  enum class Mode { Echo, TempoDelay, Doubler, Chorus, Flanger };
  explicit DelayModPlugin(Mode m) : mode_(m) {
    defineParam("wet", (m == Mode::Doubler) ? 0.45f : 0.35f);
    defineParam("feedback", (m == Mode::Echo || m == Mode::TempoDelay) ? 0.42f : (m == Mode::Flanger ? 0.55f : 0.1f));
    defineParam("timeMs", (m == Mode::Doubler) ? 24.0f : 320.0f);
    defineParam("division", 0.5f);
    defineParam("rateHz", (m == Mode::Flanger) ? 0.35f : 1.2f);
  }
  PluginInfo info() const override {
    switch (mode_) {
      case Mode::Echo: return {"echo", "Echo", PluginCategory::Creative, 0, true};
      case Mode::TempoDelay: return {"tempo_delay", "Tempo Sync Delay", PluginCategory::Creative, 0, true};
      case Mode::Doubler: return {"doubler", "Vocal Doubler", PluginCategory::Creative, 0, true};
      case Mode::Chorus: return {"chorus", "Chorus", PluginCategory::Creative, 0, true};
      case Mode::Flanger: return {"flanger", "Flanger", PluginCategory::Creative, 0, true};
    }
    return {"echo", "Echo", PluginCategory::Creative, 0, true};
  }
  void prepare(double sr, std::size_t) override {
    sr_ = sr;
    const std::size_t maxLen = static_cast<std::size_t>(sr * 2.2) + 8;
    bufL_.assign(maxLen, 0.0f);
    bufR_.assign(maxLen, 0.0f);
    reset();
  }
  void reset() noexcept override {
    std::fill(bufL_.begin(), bufL_.end(), 0.0f);
    std::fill(bufR_.begin(), bufR_.end(), 0.0f);
    writeIdx_ = 0; lfoPhase_ = 0.0f;
  }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const std::size_t sz = bufL_.size();
    if (!sz) return;
    const float wet = std::clamp(getParam("wet", 0.35f), 0.0f, 1.0f);
    const float fb = std::clamp(getParam("feedback", 0.35f), 0.0f, 0.85f);
    const float rate = std::clamp(getParam("rateHz", 1.0f), 0.05f, 8.0f);

    float baseDelaySamp = static_cast<float>(sr_) * (getParam("timeMs", 300.0f) * 0.001f);
    if (mode_ == Mode::TempoDelay) {
      const float beatSec = 60.0f / bpm_.load(std::memory_order_relaxed);
      baseDelaySamp = static_cast<float>(sr_) * beatSec * std::clamp(getParam("division", 0.5f), 0.125f, 2.0f);
    } else if (mode_ == Mode::Chorus) {
      baseDelaySamp = static_cast<float>(sr_) * 0.018f;
    } else if (mode_ == Mode::Flanger) {
      baseDelaySamp = static_cast<float>(sr_) * 0.003f;
    }

    const float modDepth = (mode_ == Mode::Chorus) ? static_cast<float>(sr_) * 0.006f
                         : (mode_ == Mode::Flanger) ? static_cast<float>(sr_) * 0.0022f : 0.0f;

    for (std::size_t i = 0; i < n; ++i) {
      lfoPhase_ += kTwoPi * rate / static_cast<float>(sr_);
      if (lfoPhase_ >= kTwoPi) lfoPhase_ -= kTwoPi;
      const float lfoL = std::sin(lfoPhase_);
      const float lfoR = std::sin(lfoPhase_ + 1.5708f);

      const float dL = std::clamp(baseDelaySamp + lfoL * modDepth, 1.0f, static_cast<float>(sz - 2));
      const float dR = std::clamp(baseDelaySamp * (mode_ == Mode::Doubler ? 1.35f : 1.0f) + lfoR * modDepth, 1.0f, static_cast<float>(sz - 2));

      auto readBuf = [&](const std::vector<float>& b, float delay) noexcept {
        float pos = static_cast<float>(writeIdx_) - delay;
        if (pos < 0.0f) pos += static_cast<float>(sz);
        const std::size_t i0 = static_cast<std::size_t>(pos) % sz;
        const std::size_t i1 = (i0 + 1) % sz;
        const float f = pos - std::floor(pos);
        return b[i0] * (1.0f - f) + b[i1] * f;
      };

      const float tapL = readBuf(bufL_, dL);
      const float tapR = readBuf(bufR_, dR);
      const float inL = L[i], inR = R[i];
      bufL_[writeIdx_] = softSafetyClamp(inL + tapL * fb);
      bufR_[writeIdx_] = softSafetyClamp(inR + tapR * fb);
      if (++writeIdx_ >= sz) writeIdx_ = 0;

      L[i] = softSafetyClamp(inL * (1.0f - wet * 0.4f) + tapL * wet);
      R[i] = softSafetyClamp(inR * (1.0f - wet * 0.4f) + tapR * wet);
    }
  }
private:
  Mode mode_;
  double sr_{48000.0};
  std::vector<float> bufL_, bufR_;
  std::size_t writeIdx_{0};
  float lfoPhase_{0.0f};
};

// ---------------------------------------------------------------------------
// 8. Pitch Shift & Deep Voice (WSOLA)
// ---------------------------------------------------------------------------
class PitchShiftPlugin final : public IAudioPlugin {
public:
  explicit PitchShiftPlugin(bool deep) : deep_(deep) {
    defineParam("semitones", deep ? -5.0f : 2.0f);
    defineParam("wet", 1.0f);
  }
  PluginInfo info() const override {
    return deep_
      ? PluginInfo{"deep_voice", "Deep Voice", PluginCategory::Creative, StereoPitchShifter::kNominalDelay, true}
      : PluginInfo{"pitch_shift", "Pitch Shift", PluginCategory::Creative, StereoPitchShifter::kNominalDelay, true};
  }
  void prepare(double sr, std::size_t) override {
    warmL_.setParams(BiquadFilter::Type::LowShelf, sr, 180.0f, 0.7f, 4.5f);
    warmR_.setParams(BiquadFilter::Type::LowShelf, sr, 180.0f, 0.7f, 4.5f);
    reset();
  }
  void reset() noexcept override { shifter_.reset(); warmL_.reset(); warmR_.reset(); }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float semi = std::clamp(getParam("semitones", deep_ ? -5.0f : 2.0f), -12.0f, 12.0f);
    const float ratio = std::pow(2.0f, semi / 12.0f);
    const float wet = std::clamp(getParam("wet", 1.0f), 0.0f, 1.0f);
    for (std::size_t i = 0; i < n; ++i) {
      float pL = 0.0f, pR = 0.0f;
      shifter_.processSample(L[i], R[i], ratio, pL, pR);
      if (deep_) { pL = warmL_.process(pL); pR = warmR_.process(pR); }
      L[i] = softSafetyClamp(L[i] * (1.0f - wet) + pL * wet);
      R[i] = softSafetyClamp(R[i] * (1.0f - wet) + pR * wet);
    }
  }
private:
  bool deep_;
  StereoPitchShifter shifter_;
  BiquadFilter warmL_, warmR_;
};

// ---------------------------------------------------------------------------
// 9. Real Autocorrelation Chromatic Vocal Tuning (Pitch Correction)
//    Detects fundamental pitch (80-1000 Hz), quantizes to nearest chromatic
//    semitone (A4 = 440 Hz), and applies smoothed WSOLA pitch correction.
// ---------------------------------------------------------------------------
class VocalTunePlugin final : public IAudioPlugin {
public:
  VocalTunePlugin() {
    defineParam("strength", 0.9f);
    defineParam("speed", 0.25f);
  }
  PluginInfo info() const override { return {"vocal_tune", "Vocal Tuning", PluginCategory::Creative, StereoPitchShifter::kNominalDelay, true}; }
  void prepare(double sr, std::size_t) override {
    sr_ = sr;
    reset();
  }
  void reset() noexcept override {
    shifter_.reset();
    anaBuf_.fill(0.0f);
    anaPos_ = 0;
    currentRatio_ = 1.0f;
    targetRatio_ = 1.0f;
  }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float strength = std::clamp(getParam("strength", 0.9f), 0.0f, 1.0f);
    const float speed = std::clamp(getParam("speed", 0.25f), 0.02f, 1.0f);

    for (std::size_t i = 0; i < n; ++i) {
      const float mono = 0.5f * (L[i] + R[i]);
      anaBuf_[anaPos_] = mono;
      if (++anaPos_ >= kAnaLen) {
        anaPos_ = 0;
        estimateAndSnapPitch(strength);
      }
      currentRatio_ += (speed * 0.02f) * (targetRatio_ - currentRatio_);
      float oL = 0.0f, oR = 0.0f;
      shifter_.processSample(L[i], R[i], currentRatio_, oL, oR);
      L[i] = oL;
      R[i] = oR;
    }
  }
private:
  static constexpr std::size_t kAnaLen = 1024;
  void estimateAndSnapPitch(float strength) noexcept {
    // Energy check
    float e0 = 0.0f;
    for (std::size_t i = 0; i < kAnaLen; ++i) e0 += anaBuf_[i] * anaBuf_[i];
    if (e0 < 1e-3f) { targetRatio_ = 1.0f; return; }

    const std::size_t minLag = std::max<std::size_t>(16, static_cast<std::size_t>(sr_ / 1000.0));
    const std::size_t maxLag = std::min<std::size_t>(kAnaLen / 2, static_cast<std::size_t>(sr_ / 80.0));

    // Stage 1: coarse search (lag step 4, sample stride 4, sqrt-free)
    std::size_t coarseLag = 0;
    float bestCoarseSq = 0.0f;
    for (std::size_t lag = minLag; lag <= maxLag; lag += 4) {
      float c = 0.0f, nA = 1e-9f, nB = 1e-9f;
      for (std::size_t i = 0; i < kAnaLen - lag; i += 4) {
        const float a = anaBuf_[i], b = anaBuf_[i + lag];
        c += a * b; nA += a * a; nB += b * b;
      }
      if (c > 0.0f) {
        const float normSq = (c * c) / (nA * nB);
        if (normSq > bestCoarseSq) { bestCoarseSq = normSq; coarseLag = lag; }
      }
    }
    if (coarseLag == 0 || bestCoarseSq < 0.35f) { targetRatio_ = 1.0f; return; }

    // Stage 2: fine refinement (±4 around coarseLag, sample stride 2)
    auto evalNorm = [&](std::size_t lag) noexcept {
      float c = 0.0f, nA = 1e-9f, nB = 1e-9f;
      for (std::size_t i = 0; i < kAnaLen - lag; i += 2) {
        const float a = anaBuf_[i], b = anaBuf_[i + lag];
        c += a * b; nA += a * a; nB += b * b;
      }
      return c > 0.0f ? c / std::sqrt(nA * nB) : 0.0f;
    };

    const std::size_t loLag = coarseLag > minLag + 4 ? coarseLag - 4 : minLag;
    const std::size_t hiLag = std::min(maxLag, coarseLag + 4);
    std::size_t bestLag = coarseLag;
    float bestCorr = 0.0f;
    for (std::size_t lag = loLag; lag <= hiLag; ++lag) {
      const float norm = evalNorm(lag);
      if (norm > bestCorr) { bestCorr = norm; bestLag = lag; }
    }
    if (bestCorr < 0.72f || bestLag == 0) { targetRatio_ = 1.0f; return; }

    // Parabolic interpolation around bestLag for sub-sample pitch accuracy
    double refinedLag = static_cast<double>(bestLag);
    if (bestLag > minLag && bestLag < maxLag) {
      const float y0 = evalNorm(bestLag - 1);
      const float y1 = bestCorr;
      const float y2 = evalNorm(bestLag + 1);
      const float denom = y0 - 2.0f * y1 + y2;
      if (std::abs(denom) > 1e-6f) {
        refinedLag += static_cast<double>(std::clamp(0.5f * (y0 - y2) / denom, -0.5f, 0.5f));
      }
    }

    const double detectedHz = sr_ / refinedLag;
    const double midi = 69.0 + 12.0 * std::log2(detectedHz / 440.0);
    const double snappedMidi = std::round(midi);
    const double targetHz = 440.0 * std::pow(2.0, (snappedMidi - 69.0) / 12.0);
    const double rawRatio = targetHz / detectedHz;
    targetRatio_ = static_cast<float>(std::clamp(1.0 + (rawRatio - 1.0) * strength, 0.85, 1.18));
  }

  double sr_{48000.0};
  std::array<float, kAnaLen> anaBuf_{};
  std::size_t anaPos_{0};
  float currentRatio_{1.0f}, targetRatio_{1.0f};
  StereoPitchShifter shifter_;
};

// ---------------------------------------------------------------------------
// 10. Dual-Voice WSOLA Harmonizer (+3rd & +5th stereo harmony blend)
// ---------------------------------------------------------------------------
class HarmonizerPlugin final : public IAudioPlugin {
public:
  HarmonizerPlugin() {
    defineParam("semitones", 4.0f);   // Major 3rd
    defineParam("semitones2", 7.0f);  // Perfect 5th
    defineParam("wet", 0.45f);
  }
  PluginInfo info() const override { return {"harmonizer", "Harmonizer", PluginCategory::Creative, StereoPitchShifter::kNominalDelay, true}; }
  void prepare(double, std::size_t) override { reset(); }
  void reset() noexcept override { voice1_.reset(); voice2_.reset(); }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float r1 = std::pow(2.0f, std::clamp(getParam("semitones", 4.0f), -12.0f, 12.0f) / 12.0f);
    const float r2 = std::pow(2.0f, std::clamp(getParam("semitones2", 7.0f), -12.0f, 12.0f) / 12.0f);
    const float wet = std::clamp(getParam("wet", 0.45f), 0.0f, 1.0f);
    for (std::size_t i = 0; i < n; ++i) {
      float v1L = 0, v1R = 0, v2L = 0, v2R = 0;
      voice1_.processSample(L[i], R[i], r1, v1L, v1R);
      voice2_.processSample(L[i], R[i], r2, v2L, v2R);
      // Stereo spread: voice 1 leans left, voice 2 leans right
      const float harmL = v1L * 0.65f + v2L * 0.35f;
      const float harmR = v1R * 0.35f + v2R * 0.65f;
      L[i] = softSafetyClamp(L[i] * (1.0f - wet * 0.35f) + harmL * wet);
      R[i] = softSafetyClamp(R[i] * (1.0f - wet * 0.35f) + harmR * wet);
    }
  }
private:
  StereoPitchShifter voice1_, voice2_;
};

// ---------------------------------------------------------------------------
// 11. Character Voices: Robot, Telephone, Megaphone, Radio Announcer
// ---------------------------------------------------------------------------
class CharacterVoicePlugin final : public IAudioPlugin {
public:
  enum class Mode { Robot, Telephone, Megaphone, RadioAnnouncer };
  explicit CharacterVoicePlugin(Mode m) : mode_(m) {
    defineParam("freq", 95.0f);
    defineParam("drive", m == Mode::Megaphone ? 0.65f : 0.3f);
  }
  PluginInfo info() const override {
    switch (mode_) {
      case Mode::Robot: return {"robot_voice", "Robot Voice", PluginCategory::Creative, 0, true};
      case Mode::Telephone: return {"telephone", "Telephone Voice", PluginCategory::Creative, 0, true};
      case Mode::Megaphone: return {"megaphone", "Megaphone", PluginCategory::Creative, 0, true};
      case Mode::RadioAnnouncer: return {"radio_announcer", "Radio Announcer", PluginCategory::Creative, 0, true};
    }
    return {"robot_voice", "Robot Voice", PluginCategory::Creative, 0, true};
  }
  void prepare(double sr, std::size_t) override {
    sr_ = sr;
    if (mode_ == Mode::Telephone) {
      f1L_.setParams(BiquadFilter::Type::HighPass, sr, 420.0f, 0.9f);
      f1R_.setParams(BiquadFilter::Type::HighPass, sr, 420.0f, 0.9f);
      f2L_.setParams(BiquadFilter::Type::LowPass, sr, 2800.0f, 0.9f);
      f2R_.setParams(BiquadFilter::Type::LowPass, sr, 2800.0f, 0.9f);
    } else if (mode_ == Mode::Megaphone) {
      f1L_.setParams(BiquadFilter::Type::BandPass, sr, 1450.0f, 1.3f);
      f1R_.setParams(BiquadFilter::Type::BandPass, sr, 1450.0f, 1.3f);
      f2L_.setParams(BiquadFilter::Type::Peaking, sr, 2400.0f, 1.6f, 6.0f);
      f2R_.setParams(BiquadFilter::Type::Peaking, sr, 2400.0f, 1.6f, 6.0f);
    } else if (mode_ == Mode::RadioAnnouncer) {
      f1L_.setParams(BiquadFilter::Type::LowShelf, sr, 140.0f, 0.7f, 5.5f);
      f1R_.setParams(BiquadFilter::Type::LowShelf, sr, 140.0f, 0.7f, 5.5f);
      f2L_.setParams(BiquadFilter::Type::Peaking, sr, 3200.0f, 1.0f, 4.0f);
      f2R_.setParams(BiquadFilter::Type::Peaking, sr, 3200.0f, 1.0f, 4.0f);
    }
    reset();
  }
  void reset() noexcept override { f1L_.reset(); f1R_.reset(); f2L_.reset(); f2R_.reset(); phase_ = 0.0f; }
  void process(float* L, float* R, std::size_t n) noexcept override {
    const float f = std::clamp(getParam("freq", 95.0f), 20.0f, 600.0f);
    const float drive = std::clamp(getParam("drive", 0.5f), 0.0f, 1.0f);
    for (std::size_t i = 0; i < n; ++i) {
      if (mode_ == Mode::Robot) {
        phase_ += kTwoPi * f / static_cast<float>(sr_);
        if (phase_ >= kTwoPi) phase_ -= kTwoPi;
        const float mod = std::sin(phase_);
        L[i] *= mod;
        R[i] *= mod;
      } else if (mode_ == Mode::Telephone) {
        L[i] = std::tanh(f2L_.process(f1L_.process(L[i])) * 1.4f);
        R[i] = std::tanh(f2R_.process(f1R_.process(R[i])) * 1.4f);
      } else if (mode_ == Mode::Megaphone) {
        const float g = 1.8f + drive * 4.0f;
        L[i] = std::tanh(f2L_.process(f1L_.process(L[i])) * g) * 0.85f;
        R[i] = std::tanh(f2R_.process(f1R_.process(R[i])) * g) * 0.85f;
      } else {
        L[i] = std::tanh(f2L_.process(f1L_.process(L[i])) * 1.35f) * 0.9f;
        R[i] = std::tanh(f2R_.process(f1R_.process(R[i])) * 1.35f) * 0.9f;
      }
    }
  }
private:
  Mode mode_;
  double sr_{48000.0};
  BiquadFilter f1L_, f1R_, f2L_, f2R_;
  float phase_{0.0f};
};

// ---------------------------------------------------------------------------
// 12. Live Sound Protection: Feedback Suppressor Plugin wrapper
// ---------------------------------------------------------------------------
class FeedbackSuppressorPlugin final : public IAudioPlugin {
public:
  FeedbackSuppressorPlugin() { defineParam("sensitivity", 0.75f); }
  PluginInfo info() const override {
    return {"feedback_suppressor", "Feedback Suppressor", PluginCategory::Protection, 0, true};
  }
  void prepare(double sr, std::size_t) override { supL_.prepare(sr); supR_.prepare(sr); }
  void reset() noexcept override { supL_.reset(); supR_.reset(); }
  void process(float* L, float* R, std::size_t n) noexcept override {
    if (consumeParamsDirty()) {
      const float s = getParam("sensitivity", 0.75f);
      supL_.setSensitivity(s); supR_.setSensitivity(s);
    }
    for (std::size_t i = 0; i < n; ++i) {
      L[i] = supL_.processSample(L[i]);
      R[i] = supR_.processSample(R[i]);
    }
  }
private:
  FeedbackSuppressor supL_, supR_;
};

} // namespace

ExternalPluginHostCapabilities probeExternalPluginHost() {
  ExternalPluginHostCapabilities caps;
  caps.platformNote = "Built-in DjFila native DSP rack (26 plugins) active; third-party VST3/CLAP/AU/LV2 hosting remains disabled until out-of-process sandboxing is integrated.";
  return caps;
}

std::vector<PluginInfo> listBuiltInPlugins() {
  static const std::vector<std::string> ids = {
    "vocal_eq", "noise_gate", "noise_reduction", "compressor", "de_esser",
    "vocal_enhancer", "expander", "limiter", "agc",
    "studio_reverb", "hall_reverb", "room_reverb", "echo", "tempo_delay",
    "doubler", "chorus", "flanger", "pitch_shift", "vocal_tune",
    "harmonizer", "robot_voice", "telephone", "megaphone", "deep_voice",
    "radio_announcer", "feedback_suppressor"
  };
  std::vector<PluginInfo> out;
  out.reserve(ids.size());
  for (const auto& id : ids) {
    if (auto p = createBuiltInPlugin(id)) out.push_back(p->info());
  }
  return out;
}

std::unique_ptr<IAudioPlugin> createBuiltInPlugin(const std::string& id) {
  if (id == "vocal_eq") return std::make_unique<VocalEqPlugin>();
  if (id == "noise_gate") return std::make_unique<DynamicsGatePlugin>(DynamicsGatePlugin::Mode::Gate);
  if (id == "noise_reduction") return std::make_unique<NoiseReductionPlugin>();
  if (id == "expander") return std::make_unique<DynamicsGatePlugin>(DynamicsGatePlugin::Mode::Expander);
  if (id == "compressor") return std::make_unique<CompressorPlugin>(CompressorPlugin::Mode::Compressor);
  if (id == "limiter") return std::make_unique<CompressorPlugin>(CompressorPlugin::Mode::Limiter);
  if (id == "agc") return std::make_unique<CompressorPlugin>(CompressorPlugin::Mode::Agc);
  if (id == "de_esser") return std::make_unique<DeEsserPlugin>();
  if (id == "vocal_enhancer") return std::make_unique<VocalEnhancerPlugin>();
  if (id == "studio_reverb") return std::make_unique<ReverbPlugin>(ReverbPlugin::Flavor::Studio);
  if (id == "hall_reverb") return std::make_unique<ReverbPlugin>(ReverbPlugin::Flavor::Hall);
  if (id == "room_reverb") return std::make_unique<ReverbPlugin>(ReverbPlugin::Flavor::Room);
  if (id == "echo") return std::make_unique<DelayModPlugin>(DelayModPlugin::Mode::Echo);
  if (id == "tempo_delay") return std::make_unique<DelayModPlugin>(DelayModPlugin::Mode::TempoDelay);
  if (id == "doubler") return std::make_unique<DelayModPlugin>(DelayModPlugin::Mode::Doubler);
  if (id == "chorus") return std::make_unique<DelayModPlugin>(DelayModPlugin::Mode::Chorus);
  if (id == "flanger") return std::make_unique<DelayModPlugin>(DelayModPlugin::Mode::Flanger);
  if (id == "pitch_shift") return std::make_unique<PitchShiftPlugin>(false);
  if (id == "deep_voice") return std::make_unique<PitchShiftPlugin>(true);
  if (id == "vocal_tune") return std::make_unique<VocalTunePlugin>();
  if (id == "harmonizer") return std::make_unique<HarmonizerPlugin>();
  if (id == "robot_voice") return std::make_unique<CharacterVoicePlugin>(CharacterVoicePlugin::Mode::Robot);
  if (id == "telephone") return std::make_unique<CharacterVoicePlugin>(CharacterVoicePlugin::Mode::Telephone);
  if (id == "megaphone") return std::make_unique<CharacterVoicePlugin>(CharacterVoicePlugin::Mode::Megaphone);
  if (id == "radio_announcer") return std::make_unique<CharacterVoicePlugin>(CharacterVoicePlugin::Mode::RadioAnnouncer);
  if (id == "feedback_suppressor") return std::make_unique<FeedbackSuppressorPlugin>();
  return nullptr;
}

void PluginRack::prepare(double sampleRate, std::size_t maxBlockSize) {
  sampleRate_ = sampleRate;
  maxBlockSize_ = std::max<std::size_t>(64, maxBlockSize);
  backupL_.assign(maxBlockSize_, 0.0f);
  backupR_.assign(maxBlockSize_, 0.0f);
  for (auto& s : slots_) {
    if (s.plugin) { s.plugin->prepare(sampleRate_, maxBlockSize_);s.latencySamples=s.plugin->info().latencySamples; }
  }
}

void PluginRack::reset() noexcept {
  for (auto& s : slots_) {
    if (s.plugin) s.plugin->reset();
  }
}

bool PluginRack::isBlacklisted(const std::string& id) const {
  for(const auto& f:faultRecords_) if(f->id==id) return f->blocked.load(std::memory_order_relaxed);
  return false;
}

int PluginRack::addPlugin(const std::string& id) {
  if (isBlacklisted(id)) return -1;
  auto p = createBuiltInPlugin(id);
  if (!p) return -1;
  return addCustomPlugin(std::move(p));
}

int PluginRack::addCustomPlugin(std::unique_ptr<IAudioPlugin> plugin) {
  if (!plugin) return -1;
  const std::string id = plugin->info().id;
  if (isBlacklisted(id)) return -1;
  plugin->prepare(sampleRate_, maxBlockSize_);
  // Allocate quarantine metadata and read string-valued plugin info only
  // on the cold control path, never from the render callback.
  FaultRecord* fault=nullptr;
  for (const auto& f:faultRecords_)if(f->id==id){fault=f.get();break;}
  if(!fault){faultRecords_.push_back(std::make_unique<FaultRecord>(id));fault=faultRecords_.back().get();}
  const auto latency=plugin->info().latencySamples;
  slots_.push_back({id,std::move(plugin),false,latency,fault});
  return static_cast<int>(slots_.size() - 1);
}

bool PluginRack::removePlugin(std::size_t index) {
  if (index >= slots_.size()) return false;
  slots_.erase(slots_.begin() + static_cast<std::ptrdiff_t>(index));
  return true;
}

bool PluginRack::movePlugin(std::size_t fromIndex, std::size_t toIndex) {
  if (fromIndex >= slots_.size() || toIndex >= slots_.size()) return false;
  if (fromIndex == toIndex) return true;
  auto item = std::move(slots_[fromIndex]);
  slots_.erase(slots_.begin() + static_cast<std::ptrdiff_t>(fromIndex));
  slots_.insert(slots_.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(item));
  return true;
}

void PluginRack::clear() { slots_.clear(); }

IAudioPlugin* PluginRack::pluginAt(std::size_t index) noexcept {
  return index < slots_.size() ? slots_[index].plugin.get() : nullptr;
}

std::size_t PluginRack::totalLatencySamples() const noexcept {
  std::size_t total = 0;
  for (const auto& s : slots_) {
    if (s.plugin && !s.faulted && !s.plugin->bypassed()) {
      total += s.latencySamples;
    }
  }
  return total;
}

void PluginRack::setBpm(float bpm) noexcept {
  for (auto& s : slots_) {
    if (s.plugin) s.plugin->setBpm(bpm);
  }
}

void PluginRack::process(float* L, float* R, std::size_t n) noexcept {
  if (safeMode_.load(std::memory_order_relaxed) || !n) return;
  const std::size_t cap = std::min(n, backupL_.size());
  for (auto& s : slots_) {
    if (!s.plugin || s.faulted || s.plugin->bypassed()) continue;
    std::memcpy(backupL_.data(), L, cap * sizeof(float));
    std::memcpy(backupR_.data(), R, cap * sizeof(float));
    s.plugin->process(L, R, cap);
    bool corrupted = false;
    for (std::size_t i = 0; i < cap; ++i) {
      if (!isFiniteSample(L[i]) || !isFiniteSample(R[i])) {
        corrupted = true;
        break;
      }
    }
    if (corrupted) {
      std::memcpy(L, backupL_.data(), cap * sizeof(float));
      std::memcpy(R, backupR_.data(), cap * sizeof(float));
      s.faulted = true;
      s.plugin->setBypass(true);
      crashCount_.fetch_add(1, std::memory_order_relaxed);
      if (s.faultRecord) s.faultRecord->blocked.store(true,std::memory_order_relaxed);
    }
  }
}

} // namespace djfila
