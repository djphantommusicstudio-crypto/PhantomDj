#pragma once

#include "djfila/audio_engine.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace djfila {

enum class TestToneTarget { None, Left, Right, Both, Headphone, Booth, StageMonitor };

struct SoundcheckStatus {
  bool testToneActive{false};
  TestToneTarget target{TestToneTarget::None};
  float testToneDb{-24.0f}; // Conservative default; never exceeds -12 dBFS
  float backgroundNoiseFloorDb{-70.0f};
  bool feedbackRiskWarning{false};
  float masterHeadroomDb{18.0f};
  double totalPluginLatencyMs{0.0};
  std::uint64_t availableStorageBytes{0};
  bool storageAdequate{true};
};

struct VenueProfile {
  std::string name;
  double sampleRate{48000.0};
  std::size_t bufferSize{256};
  float mic0Gain{0.5f};
  float mic0HpfHz{85.0f};
  std::string mic0Preset{"Clean Voice"};
  float backgroundNoiseDb{-60.0f};
  float masterCeiling{0.96f};
};

// Dedicated Pre-Event Soundcheck Workflow:
// Requires explicit activation for test tones, starts at conservative -24 dBFS,
// never auto-plays through main speakers, measures noise floor & storage, and
// saves/recalls local venue profiles.
class SoundcheckEngine {
public:
  void prepare(double sampleRate) noexcept;

  // Explicit test-tone activation (clamped safely <= -12 dBFS).
  void activateTestTone(TestToneTarget target, float freqHz = 1000.0f, float levelDb = -24.0f) noexcept;
  void stopTestTone() noexcept;

  // Generates conservative test tone into requested bus (called only when explicitly active).
  void renderTestTone(EngineOutputs& out, const HardwareCapabilities& caps, std::size_t n) noexcept;

  // Measure room background noise floor from live mic input buffer.
  float measureBackgroundNoise(const float* micSamples, std::size_t n) noexcept;

  // Inspect storage space on local recording directory.
  std::uint64_t checkRecordingStorage(const std::string& dirPath);

  SoundcheckStatus status(const AudioDiagnostics& diag) const noexcept;

  bool saveVenueProfile(const std::string& filePath, const VenueProfile& profile) const;
  bool loadVenueProfile(const std::string& filePath, VenueProfile& out) const;

private:
  double sampleRate_{48000.0};
  std::atomic<bool> toneActive_{false};
  std::atomic<TestToneTarget> target_{TestToneTarget::None};
  std::atomic<float> freqHz_{1000.0f};
  std::atomic<float> levelDb_{-24.0f};
  float phase_{0.0f};
  float toneEnv_{0.0f};
  float toneRampStep_{1.0f / 96.0f};
  TestToneTarget activeTarget_{TestToneTarget::None};
  float bgNoiseDb_{-70.0f};
  std::uint64_t availBytes_{0};
};

} // namespace djfila
