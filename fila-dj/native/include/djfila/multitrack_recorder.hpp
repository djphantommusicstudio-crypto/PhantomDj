#pragma once

#include "djfila/dsp_primitives.hpp"

#include <atomic>
#include <cstdint>
#include <fstream>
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

  bool active() const noexcept { return running_.load(std::memory_order_acquire); }
  RecorderStatus status() const;

private:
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
  void writeHeader(std::ofstream& f, std::uint64_t frames) const;

  double sampleRate_{48000.0};
  WavFormat format_{WavFormat::Pcm16};
  std::uint64_t minFreeBytes_{20ULL * 1024ULL * 1024ULL};
  std::vector<std::unique_ptr<Stem>> stems_;
  std::atomic<bool> running_{false};
  std::atomic<std::uint64_t> droppedFrames_{0};
  std::atomic<bool> diskWarning_{false};
  mutable std::mutex errorMutex_;
  std::uint64_t segmentBytes_{};
  std::string lastError_;
  std::thread writer_;
};

} // namespace djfila
