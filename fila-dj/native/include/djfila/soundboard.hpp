#pragma once

#include "djfila/dsp_primitives.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace djfila {

// Zero-allocation real-time 8-pad live performance soundboard synthesizer.
// Matches Live.qml sampler pads:
//   0: Air Horn, 1: Sub Drop, 2: Siren, 3: Riser,
//   4: Scratch, 5: Clap, 6: Kick, 7: Hi-Hat.
// Supports concurrent polyphonic playback, independent volume, and instant stopAll().
class SoundboardEngine {
public:
  static constexpr std::size_t kPadCount = 8;

  void prepare(double sampleRate) noexcept;
  void setVolume(float gain01) noexcept;
  float volume() const noexcept { return volume_.target(); }

  // Thread-safe trigger / stopAll (can be called directly from UI or MIDI thread).
  void triggerPad(int padIdx) noexcept;
  void stopAll() noexcept;
  bool anyActive() const noexcept;

  // Real-time audio callback render (lock-free, allocation-free).
  void render(float* outL, float* outR, std::size_t n) noexcept;

private:
  struct Voice {
    std::atomic<std::uint64_t> triggerTick{0};
    std::uint64_t seenTick{0};
    std::uint64_t activeSinceTick{0};
    bool active{false};
    float timeSec{0.0f};
    float durationSec{0.5f};
    float phase1{0.0f};
    float phase2{0.0f};
    std::uint32_t rng{0x12345678u};
  };

  double sampleRate_{48000.0};
  SmoothedParam volume_{0.75f};
  std::atomic<std::uint64_t> eventClock_{1};
  std::atomic<std::uint64_t> stopTick_{0};
  std::array<Voice, kPadCount> voices_{};
};

} // namespace djfila
