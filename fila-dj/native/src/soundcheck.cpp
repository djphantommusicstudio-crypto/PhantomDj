#include "djfila/soundcheck.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace djfila {

void SoundcheckEngine::prepare(double sampleRate) noexcept {
  sampleRate_ = std::max(8000.0, sampleRate);
  phase_ = 0.0f;
}

void SoundcheckEngine::activateTestTone(TestToneTarget target, float freqHz, float levelDb) noexcept {
  if (target == TestToneTarget::None) {
    stopTestTone();
    return;
  }
  freqHz_.store(std::clamp(freqHz, 100.0f, 8000.0f), std::memory_order_relaxed);
  // Safety cap: never allow soundcheck test tone above -12 dBFS.
  levelDb_.store(std::clamp(levelDb, -48.0f, -12.0f), std::memory_order_relaxed);
  target_.store(target, std::memory_order_relaxed);
  toneActive_.store(true, std::memory_order_release);
}

void SoundcheckEngine::stopTestTone() noexcept {
  toneActive_.store(false, std::memory_order_release);
  target_.store(TestToneTarget::None, std::memory_order_relaxed);
}

void SoundcheckEngine::renderTestTone(EngineOutputs& out, const HardwareCapabilities& caps, std::size_t n) noexcept {
  if (!toneActive_.load(std::memory_order_acquire) || !n) return;
  const TestToneTarget tgt = target_.load(std::memory_order_relaxed);
  const float amp = dbToLinear(std::clamp(levelDb_.load(std::memory_order_relaxed), -48.0f, -12.0f));
  const float inc = kTwoPi * freqHz_.load(std::memory_order_relaxed) / static_cast<float>(sampleRate_);

  for (std::size_t i = 0; i < n; ++i) {
    const float s = amp * std::sin(phase_);
    phase_ += inc;
    if (phase_ >= kTwoPi) phase_ -= kTwoPi;

    switch (tgt) {
      case TestToneTarget::Left:
        if (out.masterL) out.masterL[i] += s;
        break;
      case TestToneTarget::Right:
        if (out.masterR) out.masterR[i] += s;
        break;
      case TestToneTarget::Both:
        if (out.masterL) out.masterL[i] += s;
        if (out.masterR) out.masterR[i] += s;
        break;
      case TestToneTarget::Headphone:
        if (out.headphoneL) out.headphoneL[i] += s;
        if (out.headphoneR) out.headphoneR[i] += s;
        break;
      case TestToneTarget::Booth:
        if (caps.supportsIndependentBoothBus()) {
          if (out.boothL) out.boothL[i] += s;
          if (out.boothR) out.boothR[i] += s;
        }
        break;
      case TestToneTarget::StageMonitor:
        if (caps.supportsStageMonitorBus()) {
          if (out.stageL) out.stageL[i] += s;
          if (out.stageR) out.stageR[i] += s;
        }
        break;
      case TestToneTarget::None:
        break;
    }
  }
}

float SoundcheckEngine::measureBackgroundNoise(const float* micSamples, std::size_t n) noexcept {
  if (!micSamples || !n) return bgNoiseDb_;
  double sq = 0.0;
  for (std::size_t i = 0; i < n; ++i) sq += static_cast<double>(micSamples[i] * micSamples[i]);
  const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(n)));
  bgNoiseDb_ = linearToDb(rms);
  return bgNoiseDb_;
}

std::uint64_t SoundcheckEngine::checkRecordingStorage(const std::string& dirPath) {
  std::error_code ec;
  const auto sp = std::filesystem::space(dirPath.empty() ? "." : dirPath, ec);
  availBytes_ = ec ? 0 : static_cast<std::uint64_t>(sp.available);
  return availBytes_;
}

SoundcheckStatus SoundcheckEngine::status(const AudioDiagnostics& diag) const noexcept {
  SoundcheckStatus st;
  st.testToneActive = toneActive_.load(std::memory_order_relaxed);
  st.target = target_.load(std::memory_order_relaxed);
  st.testToneDb = levelDb_.load(std::memory_order_relaxed);
  st.backgroundNoiseFloorDb = bgNoiseDb_;
  st.feedbackRiskWarning = bgNoiseDb_ > -34.0f;
  st.masterHeadroomDb = diag.headroomDb;
  st.totalPluginLatencyMs = diag.sampleRate > 0.0
    ? (static_cast<double>(diag.totalPluginLatencySamples) / diag.sampleRate) * 1000.0
    : 0.0;
  st.availableStorageBytes = availBytes_;
  st.storageAdequate = availBytes_ == 0 || availBytes_ >= 50ULL * 1024ULL * 1024ULL;
  return st;
}

bool SoundcheckEngine::saveVenueProfile(const std::string& filePath, const VenueProfile& p) const {
  std::ofstream f(filePath, std::ios::trunc);
  if (!f.is_open()) return false;
  f << "name=" << p.name << "\n"
    << "sampleRate=" << p.sampleRate << "\n"
    << "bufferSize=" << p.bufferSize << "\n"
    << "mic0Gain=" << std::clamp(p.mic0Gain, 0.0f, 0.85f) << "\n"
    << "mic0HpfHz=" << p.mic0HpfHz << "\n"
    << "mic0Preset=" << p.mic0Preset << "\n"
    << "backgroundNoiseDb=" << p.backgroundNoiseDb << "\n"
    << "masterCeiling=" << p.masterCeiling << "\n";
  return f.good();
}

bool SoundcheckEngine::loadVenueProfile(const std::string& filePath, VenueProfile& out) const {
  std::ifstream f(filePath);
  if (!f.is_open()) return false;
  std::string line;
  while (std::getline(f, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq);
    const std::string v = line.substr(eq + 1);
    try {
      if (k == "name") out.name = v;
      else if (k == "sampleRate") out.sampleRate = std::stod(v);
      else if (k == "bufferSize") out.bufferSize = static_cast<std::size_t>(std::stoul(v));
      else if (k == "mic0Gain") out.mic0Gain = std::clamp(std::stof(v), 0.0f, 0.85f);
      else if (k == "mic0HpfHz") out.mic0HpfHz = std::stof(v);
      else if (k == "mic0Preset") out.mic0Preset = v;
      else if (k == "backgroundNoiseDb") out.backgroundNoiseDb = std::stof(v);
      else if (k == "masterCeiling") out.masterCeiling = std::stof(v);
    } catch (...) {}
  }
  return !out.name.empty();
}

} // namespace djfila
