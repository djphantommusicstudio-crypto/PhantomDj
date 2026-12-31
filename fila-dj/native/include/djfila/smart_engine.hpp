#pragma once

#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

struct sqlite3;

namespace djfila {

enum class SmartMode { Manual, Assisted, Automatic };

struct SuggestedCue {
  std::string label;
  double timeSec{0.0};
};

struct SuggestedLoop {
  std::string label;
  double startSec{0.0};
  double endSec{0.0};
};

struct SmartAnalysisResult {
  std::string trackId;
  std::string name;
  std::string signature;
  int cacheVersion{5};
  bool fromCache{false};
  bool manualOverride{false};

  double durationSec{0.0};
  double bpm{0.0};
  double tempoVarianceBpm{0.0};
  bool isVariableTempo{false};
  double beatOffsetSec{0.0};
  std::string key;
  std::string camelot;
  double energy{0.0};
  double lufs{-70.0};
  double dynamicRangeDb{0.0};
  double recommendedGainDb{0.0};
  double leadingSilenceSec{0.0};
  double trailingSilenceSec{0.0};
  double introEndSec{0.0};
  double outroStartSec{0.0};
  double vocalPresence{0.0};
  double bassPresence{0.0};
  double bpmConfidence{0.0};
  double keyConfidence{0.0};
  std::vector<SuggestedCue> suggestedCues;
  std::vector<SuggestedLoop> suggestedLoops;
};

// Public analysis BPM is unknown unless there is credible evidence or an
// explicit user-confirmed grid. The render engine's safe fallback is separate.
inline bool hasKnownTempo(const SmartAnalysisResult& result) noexcept {
  return std::isfinite(result.bpm) && result.bpm>=40.0 && result.bpm<=260.0 &&
      (result.manualOverride || (std::isfinite(result.bpmConfidence) && result.bpmConfidence>=0.38));
}
struct TempoEstimate {
  double bpm{};
  double beatOffsetSec{}; // phase relative to the start of the entire track
  double confidence{};
  double varianceBpm{}; // disagreement across independently decoded windows
};

struct NextTrackRecommendation {
  SmartAnalysisResult track;
  int score{0};
  bool harmonic{false};
  double bpmDeltaPct{100.0};
  std::string reason;
};

struct TransitionPlan {
  int bars{8};
  double durationSec{0.0};
  double exitSec{0.0};
  double entrySec{0.0};
  bool harmonic{false};
  bool vocalCollision{false};
  bool bassCollision{false};
  double gainMatchDb{0.0};
  std::string style{"fade"}; // fade | cut | filter | echo
  std::string eqAdvice;
};

// Native C++20 Smart Engine: background worker thread + SQLite3 versioned cache
// + deterministic DSP track analysis + Manual/Assisted/Automatic mixing assistant.
class SmartEngine {
public:
  explicit SmartEngine(const std::string& dbPath = ":memory:");
  ~SmartEngine();

  SmartEngine(const SmartEngine&) = delete;
  SmartEngine& operator=(const SmartEngine&) = delete;

  // Synchronous & background-worker track analysis (never called on audio thread).
  SmartAnalysisResult analyzeSync(
      const std::vector<float>& L,
      const std::vector<float>& R,
      double sampleRate,
      const std::string& trackId,
      const std::string& name,
      const std::string& signature = "",
      bool force = false,
      double sourceDurationSec = 0.0);

  // Bounded later-window rhythm-only analysis. No full track PCM allocation,
  // transport mutation or GUI-thread DSP is needed to recover an intro guess.
  static TempoEstimate estimateTempo(const std::vector<float>& L,
      const std::vector<float>& R,double sampleRate,double windowStartSec=0.0);
  bool refineCachedTempo(const SmartAnalysisResult& opening,const TempoEstimate& estimate,
                         SmartAnalysisResult& refined);

  void analyzeAsync(
      std::vector<float> L,
      std::vector<float> R,
      double sampleRate,
      std::string trackId,
      std::string name,
      std::string signature,
      std::function<void(SmartAnalysisResult)> onDone);

  bool loadCached(const std::string& trackId, const std::string& signature, SmartAnalysisResult& out,
                  bool allowLegacyManual = false);
  SmartAnalysisResult applyManualOverride(const std::string& trackId, double bpm, const std::string& camelot, double beatOffsetSec);
  std::vector<SmartAnalysisResult> listCachedTracks();

  // Mixing Assistant & Operating Modes
  void setMode(SmartMode mode) noexcept;
  SmartMode mode() const noexcept { return mode_.load(std::memory_order_relaxed); }
  bool canAutomate() const noexcept { return mode_.load(std::memory_order_relaxed) == SmartMode::Automatic && !manualTakeover_.load(std::memory_order_relaxed); }
  void interruptForManualTakeover() noexcept;

  static bool isHarmonicMatch(const std::string& camelotA, const std::string& camelotB);
  static std::vector<NextTrackRecommendation> recommendNextTracks(
      const SmartAnalysisResult& active,
      const std::vector<SmartAnalysisResult>& library,
      const std::string& progression = "maintain");
  static TransitionPlan planTransition(
      const SmartAnalysisResult& fromTrack,
      const SmartAnalysisResult& toTrack,
      int bars = 8);

private:
  struct Job {
    std::vector<float> L;
    std::vector<float> R;
    double sampleRate{48000.0};
    std::string trackId;
    std::string name;
    std::string signature;
    std::function<void(SmartAnalysisResult)> callback;
  };

  void workerLoop();
  void initDb(const std::string& dbPath);
  void saveToDb(const SmartAnalysisResult& r);

  sqlite3* db_{nullptr};
  std::mutex dbMutex_;

  std::atomic<SmartMode> mode_{SmartMode::Manual};
  std::atomic<bool> manualTakeover_{false};

  std::mutex queueMutex_;
  std::condition_variable queueCv_;
  std::queue<Job> jobs_;
  bool stopWorker_{false};
  std::thread worker_;
};

} // namespace djfila
