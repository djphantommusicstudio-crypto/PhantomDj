#pragma once

#include "djfila/dsp_primitives.hpp"

#include <atomic>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace djfila {

enum class WavFormat { Pcm16, Float32 };

struct RecorderStemSpec {
  std::string name;     // e.g. "master", "music", "mic", "mic0", "deck0"
  std::string filePath;
};

struct RecorderStatus {
  bool active{false};
  WavFormat format{WavFormat::Pcm16};
  std::uint64_t framesWritten{0};
  std::uint64_t droppedFrames{0};
  std::uint64_t bytesWritten{0};
  std::size_t queuedFrames{0};
  bool diskWarning{false};
  std::string lastError;
};

struct RecorderStereoBlock {
  const float* left{};
  const float* right{};
};

// Generation-tagged, single-producer admission. The RT path makes one CAS,
// never waits. Closing rejects new and stale blocks; the control owner waits
// for an already admitted block before retiring the session's storage.
class RecorderAdmission {
public:
  static constexpr std::uint64_t kClosed=std::uint64_t(1)<<63;
  static constexpr std::uint64_t kBusy=1;
  std::uint64_t token() const noexcept { return state_.load(std::memory_order_acquire)&~kBusy; }
  bool tryEnter(std::uint64_t token) noexcept {
    if(token&(kClosed|kBusy))return false;
    return state_.compare_exchange_strong(token,token|kBusy,std::memory_order_acq_rel,std::memory_order_acquire);
  }
  void leave() noexcept {state_.fetch_and(~kBusy,std::memory_order_release);}
  void close() noexcept {state_.fetch_or(kClosed,std::memory_order_acq_rel);}
  bool busy() const noexcept {return (state_.load(std::memory_order_acquire)&kBusy)!=0;}
  void reopen() noexcept {
    const auto previous=state_.load(std::memory_order_relaxed);
    state_.store(((previous&~(kClosed|kBusy))+2)&~kClosed,std::memory_order_release);
  }
private:
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  std::atomic<std::uint64_t> state_{kClosed};
};

// Lock-free background-thread multitrack WAV recorder (16-bit PCM or 32-bit IEEE Float).
// Real-time audio thread pushes stereo frames into preallocated SPSC ring buffers
// with zero heap allocations and zero file I/O; background thread streams to disk
// and keeps RIFF/data headers crash-safe. Recording failures NEVER block playback.
class MultitrackWavRecorder {
public:
  MultitrackWavRecorder() = default;
  ~MultitrackWavRecorder();

  MultitrackWavRecorder(const MultitrackWavRecorder&) = delete;
  MultitrackWavRecorder& operator=(const MultitrackWavRecorder&) = delete;

  bool start(
      double sampleRate,
      WavFormat format,
      const std::vector<RecorderStemSpec>& stems,
      std::uint64_t minFreeBytes = 20ULL * 1024ULL * 1024ULL,
      std::uint64_t segmentBytes = 0xffff0000ULL);

  void stop();

  // Real-time audio thread entry point (lock-free, allocation-free).
  void pushStemStereo(std::size_t stemIdx, const float* L, const float* R, std::size_t n) noexcept;

  std::uint64_t captureToken() const noexcept {return admission_.token();}
  void pushStereoBatch(std::uint64_t token,const RecorderStereoBlock* stems,std::size_t count,std::size_t frames) noexcept;
  bool active() const noexcept {return (captureToken()&RecorderAdmission::kClosed)==0 && running_.load(std::memory_order_acquire);}
  RecorderStatus status() const;

private:
  friend struct RecorderLifecycleTestAccess;
  // Test-only synchronization point; unset in all production instances.
  std::function<void()> afterEmptyScan_;
  struct Stem {
    std::string name;
    std::string path;
    std::ofstream file;
    LockFreeSpsc<float, 65536> ring; // Interleaved stereo floats (32,768 stereo frames)
    std::atomic_uint64_t framesWritten{0};
    std::uint64_t segmentFrames{};
    std::atomic_uint32_t part{};
  };

  void writerLoop();
  void pushAccepted(std::size_t stemIdx,const float* L,const float* R,std::size_t n) noexcept;
  void writeHeader(std::ofstream& f, std::uint64_t frames) const;

  double sampleRate_{48000.0};
  WavFormat format_{WavFormat::Pcm16};
  std::uint64_t minFreeBytes_{20ULL * 1024ULL * 1024ULL};
  std::vector<std::unique_ptr<Stem>> stems_;
  RecorderAdmission admission_;
  std::atomic<bool> running_{false};
  std::atomic<std::uint64_t> droppedFrames_{0};
  std::atomic<bool> diskWarning_{false};
  mutable std::mutex errorMutex_;
  std::uint64_t segmentBytes_{};
  std::string lastError_;
  std::thread writer_;
};

} // namespace djfila

