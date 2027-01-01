#include "djfila/multitrack_recorder.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>

namespace djfila {

MultitrackWavRecorder::~MultitrackWavRecorder() {
  stop();
}

void MultitrackWavRecorder::writeHeader(std::ofstream& f, std::uint64_t frames) const {
  const std::uint16_t audioFmt = (format_ == WavFormat::Float32) ? 3 : 1;
  const std::uint16_t bits = (format_ == WavFormat::Float32) ? 32 : 16;
  const std::uint16_t blockAlign = static_cast<std::uint16_t>(2 * (bits / 8));
  const std::uint32_t sr = static_cast<std::uint32_t>(sampleRate_);
  const std::uint32_t byteRate = sr * blockAlign;
  const std::uint32_t dataBytes = static_cast<std::uint32_t>(std::min<std::uint64_t>(0xffff0000ULL, frames * blockAlign));

  std::array<std::uint8_t, 44> hdr{};
  auto putU32 = [&](std::size_t off, std::uint32_t v) {
    hdr[off] = static_cast<std::uint8_t>(v & 0xff);
    hdr[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
    hdr[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
    hdr[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xff);
  };
  auto putU16 = [&](std::size_t off, std::uint16_t v) {
    hdr[off] = static_cast<std::uint8_t>(v & 0xff);
    hdr[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
  };
  std::memcpy(hdr.data(), "RIFF", 4);
  putU32(4, 36 + dataBytes);
  std::memcpy(hdr.data() + 8, "WAVEfmt ", 8);
  putU32(16, 16);
  putU16(20, audioFmt);
  putU16(22, 2);
  putU32(24, sr);
  putU32(28, byteRate);
  putU16(32, blockAlign);
  putU16(34, bits);
  std::memcpy(hdr.data() + 36, "data", 4);
  putU32(40, dataBytes);

  f.seekp(0, std::ios::beg);
  f.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
  f.seekp(0, std::ios::end);
}

bool MultitrackWavRecorder::start(
    double sampleRate,
    WavFormat format,
    const std::vector<RecorderStemSpec>& stems,
    std::uint64_t minFreeBytes, std::uint64_t segmentBytes) {
  segmentBytes = std::clamp<std::uint64_t>(segmentBytes,16384,0xffff0000ULL);
  stop();
  sampleRate_ = std::max(8000.0, sampleRate);
  format_ = format;
  segmentBytes_ = segmentBytes;
  minFreeBytes_ = minFreeBytes;
  droppedFrames_.store(0, std::memory_order_relaxed);
  diskWarning_.store(false, std::memory_order_relaxed);
  lastError_.clear();

  if (stems.empty()) {
    lastError_ = "No recording stems specified";
    return false;
  }

  // Storage space pre-check
  std::error_code ec;
  const auto parent = std::filesystem::path(stems[0].filePath).parent_path();
  const auto sp = std::filesystem::space(parent.empty() ? std::filesystem::path(".") : parent, ec);
  if (!ec && sp.available < minFreeBytes_) {
    diskWarning_.store(true, std::memory_order_relaxed);
    lastError_ = "Insufficient disk storage for recording";
    return false;
  }

  stems_.clear();
  for (const auto& spec : stems) {
    auto s = std::make_unique<Stem>();
    s->name = spec.name;
    s->path = spec.filePath;
    s->file.open(spec.filePath, std::ios::binary | std::ios::trunc);
    if (!s->file.is_open()) {
      lastError_ = "Failed to open recording file: " + spec.filePath;
      stems_.clear();
      return false;
    }
    writeHeader(s->file, 0);
    stems_.push_back(std::move(s));
  }

  running_.store(true, std::memory_order_release);
  // Publish the initialized storage before launching the writer. An early
  // writer failure can then close admission without a later reopen undoing it.
  admission_.reopen();
  try {
    writer_ = std::thread(&MultitrackWavRecorder::writerLoop, this);
  } catch (const std::system_error&) {
    admission_.close();
    running_=false;
    lastError_="Recording writer could not start";
    stop();
    return false;
  }
  return true;
}

void MultitrackWavRecorder::stop() {
  admission_.close();
  // Control thread only: writer stays alive while the bounded, already
  // admitted render block finishes. No producer can enter after close.
  while(admission_.busy())std::this_thread::yield();
  running_.store(false,std::memory_order_release);
  if (writer_.joinable()) writer_.join();
  for (auto& s : stems_) {
    if (s && s->file.is_open()) {
      writeHeader(s->file, s->segmentFrames);
      s->file.flush();
      s->file.close();
    }
  }
}

void MultitrackWavRecorder::pushStemStereo(std::size_t stemIdx, const float* L, const float* R, std::size_t n) noexcept {
  if(!L || !n || !admission_.tryEnter(captureToken()))return;
  struct Release {RecorderAdmission& a;~Release(){a.leave();}} release{admission_};
  if(stemIdx>=stems_.size())return;
  pushAccepted(stemIdx,L,R,n);
}

void MultitrackWavRecorder::pushStereoBatch(std::uint64_t token,const RecorderStereoBlock* blocks,std::size_t count,std::size_t n) noexcept {
  if(!blocks || !n || !count || !admission_.tryEnter(token))return;
  struct Release {RecorderAdmission& a;~Release(){a.leave();}} release{admission_};
  if(count!=stems_.size())return;
  // All stems accept the same prefix, so ring pressure cannot skew stems.
  // Only the consumer can increase available space after this snapshot.
  std::size_t accepted=n;
  for(std::size_t i=0;i<count;++i) {
    if(!blocks[i].left)return;
    accepted=std::min(accepted,(65536-1-stems_[i]->ring.available())/2);
  }
  for(std::size_t i=0;i<count;++i)if(accepted)
    pushAccepted(i,blocks[i].left,blocks[i].right,accepted);
  if(accepted<n)droppedFrames_.fetch_add((n-accepted)*count,std::memory_order_relaxed);
}

void MultitrackWavRecorder::pushAccepted(std::size_t stemIdx,const float* L,const float* R,std::size_t n) noexcept {
  auto& ring = stems_[stemIdx]->ring;
  const float* rPtr = R ? R : L;
  float interleaved[512];
  std::size_t pos = 0;
  while (pos < n) {
    const std::size_t chunk = std::min<std::size_t>(256, n - pos);
    for (std::size_t i = 0; i < chunk; ++i) {
      interleaved[i * 2] = L[pos + i];
      interleaved[i * 2 + 1] = rPtr[pos + i];
    }
    const std::size_t pushed = ring.push(interleaved, chunk * 2, 2);
    if (pushed < chunk * 2) {
      droppedFrames_.fetch_add((chunk * 2 - pushed) / 2, std::memory_order_relaxed);
    }
    pos += chunk;
  }
}

void MultitrackWavRecorder::writerLoop() {
  std::array<float, 4096> tmp{};
  std::array<std::int16_t, 4096> pcm16{};
  int flushCounter = 0;

  auto fail=[this](const std::string& error) {
    std::lock_guard lock(errorMutex_);
    lastError_=error;
    diskWarning_=true;
    admission_.close();
    running_=false;
  };
  const auto limit=segmentBytes_/(format_==WavFormat::Float32 ? 8 : 4);
  while (true) {
    bool anyData = false;
    for (auto& s : stems_) {
      if (!s || !s->file.is_open()) continue;
      if (s->segmentFrames==limit) {
        if (!s->ring.available()) continue;
        writeHeader(s->file,s->segmentFrames);
        s->file.close();
        if (!s->file) return fail("Segment finalization failed");
        auto next=s->path+".part"+std::to_string(++s->part)+".wav";
        std::error_code ec;
        if (std::filesystem::exists(next,ec) || ec) return fail("Unsafe segment destination");
        s->file.open(next,std::ios::binary);
        if (!s->file) return fail("Segment creation failed");
        s->segmentFrames=0;
        writeHeader(s->file,0);
      }
      const auto got=s->ring.pop(tmp.data(),std::min<std::uint64_t>(tmp.size(),2*(limit-s->segmentFrames)));
      if (got >= 2) {
        anyData = true;
        const std::size_t pairs = got / 2;
        if (format_ == WavFormat::Float32) {
          s->file.write(reinterpret_cast<const char*>(tmp.data()), static_cast<std::streamsize>(pairs * 2 * sizeof(float)));
        } else {
          for (std::size_t i = 0; i < pairs * 2; ++i) {
            pcm16[i] = static_cast<std::int16_t>(std::clamp(tmp[i], -1.0f, 1.0f) * 32767.0f);
          }
          s->file.write(reinterpret_cast<const char*>(pcm16.data()), static_cast<std::streamsize>(pairs * 2 * sizeof(std::int16_t)));
        }
        if (!s->file.good()) return fail("Write error during recording");
        s->framesWritten += pairs;
        s->segmentFrames += pairs;
      }
    }

    if (++flushCounter >= 40) {
      flushCounter = 0;
      // Crash-safe periodic RIFF header update so abrupt shutdown still yields valid WAV
      for (auto& s : stems_) {
        if (s && s->file.is_open()) {
          writeHeader(s->file, s->segmentFrames);
          s->file.flush();
          if (!s->file) return fail("Recording flush failed");
          std::error_code ec;
          auto sp=std::filesystem::space(s->path,ec);
          if (ec || sp.available<minFreeBytes_) return fail("Recording storage unavailable or low");
        }
      }
    }

    if (!anyData) {
      if (afterEmptyScan_) afterEmptyScan_();
      if (!running_.load(std::memory_order_acquire)) {
        // The preceding scan may predate the last admitted producer block.
        // stop() closes admission and waits for that block before clearing
        // running_; only this fresh scan can prove the queues are drained.
        if (std::none_of(stems_.begin(),stems_.end(),[](const auto& s) {
          return s && s->ring.available()!=0;
        })) break;
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
}

RecorderStatus MultitrackWavRecorder::status() const {
  RecorderStatus st;
  st.active = active();
  st.format = format_;
  st.droppedFrames = droppedFrames_.load(std::memory_order_relaxed);
  st.diskWarning = diskWarning_.load(std::memory_order_relaxed);
  { std::lock_guard lock(errorMutex_); st.lastError = lastError_; }
  const std::uint64_t bytesPerFrame = (format_ == WavFormat::Float32) ? 8 : 4;
  for (const auto& s : stems_) {
    if (!s) continue;
    st.framesWritten = std::max(st.framesWritten, s->framesWritten.load());
    st.queuedFrames = std::max(st.queuedFrames,s->ring.available()/2);
    st.bytesWritten += 44ULL*(1+s->part.load()) + s->framesWritten * bytesPerFrame;
  }
  return st;
}

} // namespace djfila

