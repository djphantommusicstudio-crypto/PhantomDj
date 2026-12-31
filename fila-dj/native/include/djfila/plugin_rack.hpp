#pragma once

#include "djfila/dsp_primitives.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace djfila {

enum class PluginCategory { Vocal, Creative, Protection };

struct PluginParamDesc {
  std::string id;
  std::string name;
  float minVal;
  float maxVal;
  float defaultVal;
};

struct PluginInfo {
  std::string id;
  std::string name;
  PluginCategory category;
  std::size_t latencySamples{0};
  bool builtIn{true};
};

// Base interface for all built-in and future external DjFila Rack plugins.
// Parameters are pre-registered in plugin constructors and stored in lock-free
// std::atomic<float> slots so UI edits NEVER race or stall the audio thread.
class IAudioPlugin {
public:
  virtual ~IAudioPlugin() = default;
  virtual PluginInfo info() const = 0;
  virtual void prepare(double sampleRate, std::size_t maxBlockSize) = 0;
  virtual void reset() noexcept = 0;
  virtual void process(float* L, float* R, std::size_t n) noexcept = 0;

  virtual void setParam(const std::string& id, float value) noexcept {
    auto it = params_.find(id);
    if (it != params_.end()) {
      it->second.store(value, std::memory_order_relaxed);
      paramsDirty_.store(true, std::memory_order_release);
      onParamChanged(id, value);
    }
  }
  virtual float getParam(const std::string& id, float fallback = 0.0f) const noexcept {
    auto it = params_.find(id);
    return it != params_.end() ? it->second.load(std::memory_order_relaxed) : fallback;
  }

  void setBypass(bool b) noexcept { bypass_.store(b, std::memory_order_relaxed); }
  bool bypassed() const noexcept { return bypass_.load(std::memory_order_relaxed); }
  void setBpm(float bpm) noexcept { bpm_.store(std::clamp(bpm, 40.0f, 220.0f), std::memory_order_relaxed); }

protected:
  void defineParam(const std::string& id, float initial) {
    params_[id].store(initial, std::memory_order_relaxed);
  }
  bool consumeParamsDirty() noexcept {
    return paramsDirty_.exchange(false, std::memory_order_acquire);
  }
  virtual void onParamChanged(const std::string&, float) noexcept {}

  std::unordered_map<std::string, std::atomic<float>> params_;
  std::atomic<bool> paramsDirty_{true};
  std::atomic<bool> bypass_{false};
  std::atomic<float> bpm_{120.0f};
};

struct ExternalPluginHostCapabilities {
  bool vst3Supported{false};
  bool clapSupported{false};
  bool auSupported{false};
  bool lv2Supported{false};
  std::string platformNote;
};

ExternalPluginHostCapabilities probeExternalPluginHost();

std::vector<PluginInfo> listBuiltInPlugins();
std::unique_ptr<IAudioPlugin> createBuiltInPlugin(const std::string& id);

class PluginRack {
public:
  void prepare(double sampleRate, std::size_t maxBlockSize);
  void reset() noexcept;

  int addPlugin(const std::string& id);
  int addCustomPlugin(std::unique_ptr<IAudioPlugin> plugin);
  bool removePlugin(std::size_t index);
  bool movePlugin(std::size_t fromIndex, std::size_t toIndex);
  void clear();

  IAudioPlugin* pluginAt(std::size_t index) noexcept;
  std::size_t count() const noexcept { return slots_.size(); }
  std::size_t totalLatencySamples() const noexcept;

  void setSafeMode(bool on) noexcept { safeMode_.store(on, std::memory_order_relaxed); }
  bool safeMode() const noexcept { return safeMode_.load(std::memory_order_relaxed); }
  void setBpm(float bpm) noexcept;

  bool isBlacklisted(const std::string& id) const;
  std::size_t crashRecoveryCount() const noexcept { return crashCount_.load(std::memory_order_relaxed); }

  void process(float* L, float* R, std::size_t n) noexcept;

private:
  struct FaultRecord {
    explicit FaultRecord(std::string name):id(std::move(name)) {}
    std::string id;
    std::atomic_bool blocked{};
  };
  struct Slot {
    std::string id;
    std::unique_ptr<IAudioPlugin> plugin;
    bool faulted{false};
    std::size_t latencySamples{};
    FaultRecord* faultRecord{};
  };

  double sampleRate_{48000.0};
  std::size_t maxBlockSize_{512};
  std::vector<Slot> slots_;
  std::vector<std::unique_ptr<FaultRecord>> faultRecords_;
  std::vector<float> backupL_;
  std::vector<float> backupR_;
  std::atomic<bool> safeMode_{false};
  std::atomic<std::size_t> crashCount_{0};
};

} // namespace djfila
