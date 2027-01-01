#pragma once
#include "djfila/audio_engine.hpp"
#include <QVariantMap>
#include <thread>
#include <mutex>
#include <atomic>
#ifdef DJFILA_HAS_LIBAV
#include "local_decoder.hpp"
#endif

class DjFilaQtIntegrationTests;

namespace djfila {
class Media final : public PlaybackSource {
 public:
  static constexpr size_t chunk = 8 * 48000;
  explicit Media(QString file) : path(std::move(file)) {}
  static QVariantMap probe(const QString& path);
  // Separate decoder for a bounded later rhythm window, never touches
  // playback slots or the render owner.
  static bool readTempoWindow(const QString& path,size_t startFrame,size_t count,
                              std::vector<float>& L,std::vector<float>& R,
                              const std::atomic_bool& cancel);
  bool prepare();
  size_t frames() const noexcept override { return length.load(); }
  bool sample(size_t, float, float&, float&) noexcept override;
  PlaybackAvailability availability(size_t frame) const noexcept override;
  bool cachedForSeek(size_t frame) noexcept override;
  void retry() noexcept override;
  QString path;
  QVariantMap tags;
  std::vector<float> left, right;
  std::atomic_uint64_t stalls{}, failures{};
  void start();
  // The provisional waveform's original decoder timeline never changes
  // when compressed padding is corrected in the transport frame count.
  size_t waveFrameCount() const noexcept {return waveFrameCount_;}
  QString waveform() const { std::lock_guard lock(waveMutex); return wave; }
 private:
  friend class ::DjFilaQtIntegrationTests; // deterministic synthetic decoder metadata fixture only
  mutable std::mutex waveMutex;
  QString wave;
  size_t waveFrameCount_{}; // assigned once by prepare before publication
 private:
  struct Slot {
    std::atomic_flag busy{};
    size_t index = SIZE_MAX;
    std::vector<float> pcm = std::vector<float>((chunk+1)*2);
  };
  std::array<Slot,3> slots_;
  std::atomic_size_t length{}, requested{};
  // Published atomically as (chunk index << 2) | PlaybackAvailability.
  std::atomic_size_t terminal{SIZE_MAX};
  std::atomic_uint64_t retryGeneration{}, terminalGeneration{};
  PlaybackAvailability fill(size_t);
#ifdef DJFILA_HAS_LIBAV
  std::unique_ptr<LocalDecoder> decoder;
  qint64 nextFrame{-1};
  std::array<float,2> overlap{};
  std::vector<float> scratch;
#endif
#if defined(Q_OS_ANDROID)
  std::thread worker;
  std::atomic_bool stopWorker{false};
#else
  std::jthread worker;
#endif
 public:
  ~Media();
};
}


