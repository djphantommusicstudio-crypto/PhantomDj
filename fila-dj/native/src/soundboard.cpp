#include "djfila/soundboard.hpp"

#include <algorithm>
#include <cmath>

namespace djfila {

void SoundboardEngine::prepare(double sampleRate) noexcept {
  sampleRate_ = std::max(8000.0, sampleRate);
  volume_.prepare(sampleRate_, 8.0f);
  for (std::size_t i = 0; i < kPadCount; ++i) {
    voices_[i].active = false;
    voices_[i].rng = 0x9e3779b9u * static_cast<std::uint32_t>(i + 1);
  }
}

void SoundboardEngine::setVolume(float gain01) noexcept {
  volume_.setTarget(std::clamp(gain01, 0.0f, 1.0f));
}

void SoundboardEngine::triggerPad(int padIdx) noexcept {
  if (padIdx < 0 || padIdx >= static_cast<int>(kPadCount)) return;
  const std::uint64_t tick = eventClock_.fetch_add(1, std::memory_order_acq_rel) + 1;
  voices_[static_cast<std::size_t>(padIdx)].triggerTick.store(tick, std::memory_order_release);
}

void SoundboardEngine::stopAll() noexcept {
  const std::uint64_t tick = eventClock_.fetch_add(1, std::memory_order_acq_rel) + 1;
  stopTick_.store(tick, std::memory_order_release);
}

bool SoundboardEngine::anyActive() const noexcept {
  const std::uint64_t st = stopTick_.load(std::memory_order_acquire);
  for (const auto& v : voices_) {
    const std::uint64_t tr = v.triggerTick.load(std::memory_order_acquire);
    if (tr > v.seenTick && tr > st) return true;
    if (v.active && st <= v.activeSinceTick) return true;
  }
  return false;
}

void SoundboardEngine::render(float* outL, float* outR, std::size_t n) noexcept {
  if (!outL || !outR || !n) return;
  std::fill(outL, outL + n, 0.0f);
  std::fill(outR, outR + n, 0.0f);

  static constexpr std::array<float, kPadCount> kDurations = {
    0.85f, // 0: Air Horn
    0.65f, // 1: Sub Drop
    0.90f, // 2: Siren
    0.95f, // 3: Riser
    0.32f, // 4: Scratch
    0.26f, // 5: Clap
    0.35f, // 6: Kick
    0.12f, // 7: Hi-Hat
  };

  const std::uint64_t st = stopTick_.load(std::memory_order_acquire);
  for (std::size_t idx = 0; idx < kPadCount; ++idx) {
    auto& v = voices_[idx];
    if (v.active && st > v.activeSinceTick) v.active = false;
    const std::uint64_t tr = v.triggerTick.load(std::memory_order_acquire);
    if (tr != v.seenTick) {
      v.seenTick = tr;
      if (tr > st) {
        v.active = true;
        v.activeSinceTick = tr;
        v.timeSec = 0.0f;
        v.durationSec = kDurations[idx];
        v.phase1 = 0.0f;
        v.phase2 = 0.0f;
      }
    }
  }

  const float dt = 1.0f / static_cast<float>(sampleRate_);
  for (std::size_t i = 0; i < n; ++i) {
    float mixL = 0.0f, mixR = 0.0f;
    for (std::size_t idx = 0; idx < kPadCount; ++idx) {
      auto& v = voices_[idx];
      if (!v.active) continue;
      const float t = v.timeSec;
      const float u = t / v.durationSec;
      if (u >= 1.0f) { v.active = false; continue; }

      auto nextNoise = [&]() noexcept {
        v.rng = v.rng * 1664525u + 1013904223u;
        return (static_cast<float>((v.rng >> 8) & 0xffff) / 32768.0f) - 1.0f;
      };

      float sL = 0.0f, sR = 0.0f;
      const float env = std::min(1.0f, t / 0.008f) * std::max(0.0f, 1.0f - u);

      switch (idx) {
        case 0: { // Air Horn (detuned dual sawtooth brass blast)
          v.phase1 += kTwoPi * 311.13f * dt;
          v.phase2 += kTwoPi * 466.16f * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          if (v.phase2 >= kTwoPi) v.phase2 -= kTwoPi;
          const float saw1 = (v.phase1 / kPi) - 1.0f;
          const float saw2 = (v.phase2 / kPi) - 1.0f;
          sL = (saw1 * 0.35f + saw2 * 0.25f) * env;
          sR = (saw1 * 0.25f + saw2 * 0.35f) * env;
          break;
        }
        case 1: { // Sub Drop (exponential pitch drop 180 -> 36 Hz)
          const float freq = 36.0f + 144.0f * std::exp(-t * 6.5f);
          v.phase1 += kTwoPi * freq * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          const float s = std::sin(v.phase1) * std::exp(-t * 3.0f) * 0.65f;
          sL = s; sR = s;
          break;
        }
        case 2: { // Siren (sweeping LFO tone)
          const float freq = 780.0f + 240.0f * std::sin(kTwoPi * 2.5f * t);
          v.phase1 += kTwoPi * freq * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          const float s = std::sin(v.phase1) * env * 0.35f;
          sL = s; sR = s;
          break;
        }
        case 3: { // Riser (upward pitch sweep + noise shimmer)
          const float freq = 180.0f * std::pow(12.0f, u);
          v.phase1 += kTwoPi * freq * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          const float ramp = u * (1.0f - std::max(0.0f, (u - 0.9f) * 10.0f));
          const float s = (std::sin(v.phase1) * 0.28f + nextNoise() * 0.14f) * ramp;
          sL = s; sR = s;
          break;
        }
        case 4: { // Scratch chirp
          const float freq = 320.0f + 780.0f * std::abs(std::sin(kTwoPi * 5.0f * t));
          v.phase1 += kTwoPi * freq * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          const float s = (std::sin(v.phase1) * 0.3f + nextNoise() * 0.18f) * env;
          sL = s * 0.9f; sR = s * 1.1f;
          break;
        }
        case 5: { // Clap (triple micro-burst noise)
          const float burst = (t < 0.01f || (t > 0.018f && t < 0.028f) || t > 0.036f) ? 1.0f : 0.25f;
          const float s = nextNoise() * burst * std::exp(-t * 16.0f) * 0.55f;
          sL = s; sR = s;
          break;
        }
        case 6: { // Punchy Club Kick
          const float freq = 48.0f + 130.0f * std::exp(-t * 38.0f);
          v.phase1 += kTwoPi * freq * dt;
          if (v.phase1 >= kTwoPi) v.phase1 -= kTwoPi;
          const float s = std::sin(v.phase1) * std::exp(-t * 11.0f) * 0.72f;
          sL = s; sR = s;
          break;
        }
        case 7: { // Crisp Hi-Hat
          const float s = nextNoise() * std::exp(-t * 42.0f) * 0.35f;
          sL = s * 0.85f; sR = s * 1.15f;
          break;
        }
      }
      mixL += sL;
      mixR += sR;
      v.timeSec += dt;
    }

    const float vol = volume_.next();
    outL[i] = std::clamp(mixL * vol, -0.95f, 0.95f);
    outR[i] = std::clamp(mixR * vol, -0.95f, 0.95f);
  }
}

} // namespace djfila
