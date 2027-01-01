#include "media.hpp"
#include "wave_band_bin.hpp"
#include "wav_reader.hpp"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#if !defined(Q_OS_ANDROID)
#include <QProcess>
#endif
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace djfila {
#if !defined(Q_OS_ANDROID) && !defined(DJFILA_HAS_LIBAV)
static QByteArray run(QString program, QStringList args, int limit) {
  QProcess p;
  auto exe = QStandardPaths::findExecutable(program);
  if (exe.isEmpty()) return {};
  p.setStandardErrorFile(QProcess::nullDevice());
  p.start(exe, QStringList{"-v","error","-protocol_whitelist","file",
    "-format_whitelist","mp3,wav,flac,aac,mov,mp4,m4a,3gp,3g2,mj2,ogg,aiff,matroska,webm,wv,ape,au"} + args);
  if (!p.waitForFinished(20000)) { p.kill(); p.waitForFinished(); return {}; }
  if (p.exitStatus()!=QProcess::NormalExit || p.exitCode() || p.bytesAvailable()>limit) return {};
  return p.readAllStandardOutput();
}
#endif

QVariantMap Media::probe(const QString& file) {
#ifdef DJFILA_HAS_LIBAV
  LocalDecoder probe;
  return probe.open(file) ? probe.metadata() : QVariantMap{};
#elif defined(Q_OS_ANDROID) || defined(PHANTOM_TEST_WAV_FALLBACK)
  WavReader reader;
  if (!reader.open(file)) return {};
  return {{"duration",reader.outputFrames()/48000.},{"tags",QVariantMap{}}};
#else
  if (!QFileInfo(file).isFile()) return {};
  auto data=run("ffprobe",{"-select_streams","a:0","-show_entries",
    "stream=codec_type:stream_tags=title,artist,album,genre:format=duration:format_tags=title,artist,album,genre",
    "-of","json","-i",file},65536);
  auto root=QJsonDocument::fromJson(data).toVariant().toMap();
  auto streams=root.value("streams").toList();
  if (streams.isEmpty()) return {};
  auto format=root.value("format").toMap();
  QVariantMap tags;
  for (const auto& source:{streams.first().toMap().value("tags").toMap(),format.value("tags").toMap()}) {
    for (auto it=source.begin();it!=source.end();++it) tags[it.key().toLower()]=it.value();
  }
  format["tags"]=tags;
  return format;
#endif
}

bool Media::readTempoWindow(const QString& file,size_t startFrame,size_t count,
                            std::vector<float>& L,std::vector<float>& R,
                            const std::atomic_bool& cancel) {
  L.clear();R.clear();
  if (cancel || count<48000 || count>12*48000 ||
      startFrame>size_t(std::numeric_limits<qint64>::max())-count) return false;
  std::vector<float> interleaved;
  int received=0;
#ifdef DJFILA_HAS_LIBAV
  LocalDecoder reader;
  if (!reader.open(file)) return false;
  interleaved.resize(2*count);
  // Keep cancellation checks between bounded reads. Seek on this private
  // decoder only; the playing Media worker continues its own stream.
  while (!cancel && size_t(received)<count) {
    const int want=int(std::min<size_t>(4096,count-size_t(received)));
    const int got=reader.read(qint64(startFrame)+received,interleaved.data()+2*received,want);
    if (got<0 || got>want) return false;
    if (!got) break;
    received+=got;
    if (got<want) break;
  }
#elif defined(Q_OS_ANDROID) || defined(PHANTOM_TEST_WAV_FALLBACK)
  WavReader reader;
  if (!reader.open(file)) return false;
  received=reader.read(qint64(startFrame),int(count),interleaved);
#else
  const auto bytes=run("ffmpeg",{"-nostdin","-xerror","-ss",QString::number(double(startFrame)/48000.,'f',6),
    "-i",file,"-map","0:a:0","-vn","-af",QStringLiteral("aresample=48000,atrim=end_sample=%1").arg(qulonglong(count)),
    "-ac","2","-f","f32le","pipe:1"},int(count*8));
  if (bytes.size()%8) return false;
  received=int(bytes.size()/8);
  interleaved.resize(2*size_t(received));
  if (received>0) std::memcpy(interleaved.data(),bytes.constData(),size_t(received)*8);
#endif
  if (cancel || received<48000 || size_t(received)>count ||
      interleaved.size()<2*size_t(received)) return false;
  L.resize(size_t(received));R.resize(size_t(received));
  for (int i=0;i<received;++i) {
    L[size_t(i)]=interleaved[2*size_t(i)];
    R[size_t(i)]=interleaved[2*size_t(i)+1];
  }
  return true;
}

bool Media::prepare() {
#ifdef DJFILA_HAS_LIBAV
  decoder=std::make_unique<LocalDecoder>();
  if (!decoder->open(path)) return false;
  auto format=decoder->metadata();
  scratch.resize(2*(chunk+1));
#else
  auto format=probe(path);
#endif
  double seconds = format["duration"].toDouble();
  if (!std::isfinite(seconds) || seconds<=0 || seconds>86400*30) return false;
  length = size_t(std::ceil(seconds*48000));
  waveFrameCount_=frames();
  wave=QString(int(std::clamp<size_t>(waveFrameCount_/480,1,65536)),QChar(48));
  tags = format["tags"].toMap();
  if (fill(0)!=PlaybackAvailability::Ready || frames()<2) return false;
  for (size_t i=0;i<std::min(chunk,frames());++i) {
    left.push_back(slots_[0].pcm[2*i]);
    right.push_back(slots_[0].pcm[2*i+1]);
  }
  return true;
}

PlaybackAvailability Media::fill(size_t index) {
  auto& slot = slots_[index%3];
  if (slot.index==index) return PlaybackAvailability::Ready;
  if (index*chunk>=frames()) return PlaybackAvailability::EndOfStream;
#ifdef DJFILA_HAS_LIBAV
  // Reopen after a read/seek error rather than retrying a poisoned codec.
  if (!decoder) {
    auto replacement=std::make_unique<LocalDecoder>();
    if (!replacement->open(path)) return PlaybackAvailability::Failed;
    decoder=std::move(replacement);
  }
  const qint64 start=qint64(index*chunk);
  const int guard=start==nextFrame ? 1 : 0;
  if (guard) std::copy(overlap.begin(),overlap.end(),scratch.begin());
  const int received=decoder->read(start+guard,scratch.data()+2*guard,int(chunk+1)-guard);
  if (received<0) { nextFrame=-1; decoder.reset(); return PlaybackAvailability::Failed; }
  if (!received && !guard) return PlaybackAvailability::EndOfStream;
  size_t n=size_t(received)+guard;
  if (n==chunk+1) {
    nextFrame=start+qint64(chunk);
    overlap={scratch[2*chunk],scratch[2*chunk+1]};
  } else nextFrame=-1;
#elif defined(Q_OS_ANDROID) || defined(PHANTOM_TEST_WAV_FALLBACK)
  WavReader reader;
  if (!reader.open(path)) return PlaybackAvailability::Failed;
  std::vector<float> tmp;
  const int received = reader.read(qint64(index * chunk), int(chunk + 1), tmp);
  if (received<0) return PlaybackAvailability::Failed;
  if (!received) return PlaybackAvailability::EndOfStream;
  const size_t n = size_t(received);
  const void* pcm = tmp.data();
#else
  auto bytes = run("ffmpeg", {"-nostdin","-xerror","-ss",QString::number(index*8),
    "-i",path,"-map","0:a:0","-vn","-af","aresample=48000,atrim=end_sample=384001",
    "-ac","2","-f","f32le","pipe:1"}, (chunk+1)*8);
  size_t n = bytes.size()/8;
  const void* pcm=bytes.constData();
#endif
  if (!n) return PlaybackAvailability::Failed;
  while (slot.busy.test_and_set()) std::this_thread::yield();
#ifdef DJFILA_HAS_LIBAV
  // Both buffers are allocated before the worker starts. Publish by swapping
  // ownership under the slot flag rather than copying megabytes while the
  // realtime reader is excluded. Only the decoder worker mutates the scratch.
  slot.pcm.swap(scratch);
#else
  std::memcpy(slot.pcm.data(),pcm,n*8);
#endif
  slot.index=index;
  if (n<=chunk) length = index*chunk+n;
  slot.busy.clear();
  // Build peaks off the callback. Unseen regions stay empty.
  QString peaks=waveform();
  const size_t total=frames();
  if (!peaks.isEmpty() && total>0) {
    WaveBandBin bandBin(48000.);
    qsizetype activeBin=-1;
    auto finishBin=[&] {
      if(activeBin>=0) {
        const unsigned code=bandBin.encoded();
        // Provisional windows may overlap a wide bin. Keep the strongest
        // peak observed until the full ordered overview replaces this map.
        if((code&15)>=(unsigned(peaks.at(activeBin).unicode()-48)&15))
          peaks[activeBin]=QChar(48+code);
      }
      bandBin.clearBin();
    };
    const auto pSize=static_cast<std::uint64_t>(peaks.size());
    // Exclude the one-frame interpolation guard (next chunk's first sample).
    for (size_t i=0;i<std::min(n,chunk) && index*chunk+i<total && index*chunk+i<waveFrameCount_;++i) {
      const float l=slot.pcm[2*i], r=slot.pcm[2*i+1];
      const auto bin=std::min<qsizetype>(peaks.size()-1,static_cast<qsizetype>((static_cast<std::uint64_t>(index*chunk+i)*pSize)/static_cast<std::uint64_t>(waveFrameCount_)));
      if(bin!=activeBin){finishBin();activeBin=bin;}
      bandBin.add(l,r);
    }
    finishBin();
    { std::lock_guard lock(waveMutex); wave=std::move(peaks); }
  }
  return PlaybackAvailability::Ready;
}

Media::~Media() {
#if defined(Q_OS_ANDROID)
  stopWorker.store(true, std::memory_order_relaxed);
  if (worker.joinable()) worker.join();
#else
  if (worker.joinable()) worker.request_stop();
#endif
}

void Media::start() {
#if defined(Q_OS_ANDROID)
  stopWorker.store(false, std::memory_order_relaxed);
  worker=std::thread([this]{
    size_t last=SIZE_MAX; unsigned attempts=0; bool prefetched=false; uint64_t generation=retryGeneration.load();
    while (!stopWorker.load(std::memory_order_relaxed)) {
#else
  worker=std::jthread([this](std::stop_token stop){
    size_t last=SIZE_MAX; unsigned attempts=0; bool prefetched=false; uint64_t generation=retryGeneration.load();
    while (!stop.stop_requested()) {
#endif
      auto i=requested.load();
      const auto retry=retryGeneration.load();
      if (i!=last || generation!=retry) {
        last=i; attempts=0; prefetched=false; generation=retry;
        terminal.store(SIZE_MAX);
      }
      if (attempts<3) {
        const auto result=fill(i);
        if (result==PlaybackAvailability::Ready) {
          attempts=0;
          terminal.store(SIZE_MAX);
          // Prefetch failure must not disable the currently playable window.
          if (!prefetched) {
            prefetched=true;
            fill(i+1);
            if (i) fill(i-1);
          }
        } else {
          if (result==PlaybackAvailability::Failed) ++failures;
          if (result==PlaybackAvailability::EndOfStream) attempts=3;
          else ++attempts;
          if (attempts>=3 && requested.load()==i) {
            terminal.store((i<<2)|static_cast<size_t>(result));
            terminalGeneration.store(generation);
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });
}

bool Media::sample(size_t frame,float frac,float& l,float& r) noexcept {
  size_t index=frame/chunk;
  if (requested.load(std::memory_order_relaxed)!=index) requested.store(index);
  auto& slot=slots_[index%3];
  if (!slot.busy.test_and_set()) {
    bool ok=slot.index==index && frame<frames();
    if (ok) {
      auto p=slot.pcm.data()+2*(frame%chunk);
      const bool next=frame+1<frames();
      l=std::lerp(p[0],next?p[2]:p[0],frac);
      r=std::lerp(p[1],next?p[3]:p[1],frac);
    }
    slot.busy.clear();
    if (ok) return true;
  }
  ++stalls;
  return false;
}
// Readiness only: the same bounded try-lock as sample(), without touching
// requested, counters, terminal state or worker. The cache has a guard
// sample for fractional interpolation at the chunk boundary.
bool Media::cachedForSeek(size_t frame) noexcept {
  const auto count=frames();
  if(count<2||frame>=count-1)return false;
  const auto index=frame/chunk;
  auto& slot=slots_[index%3];
  if(slot.busy.test_and_set())return false;
  const auto currentCount=frames();
  const bool ready=slot.index==index && currentCount>1 && frame<currentCount-1;
  slot.busy.clear();
  return ready;
}
PlaybackAvailability Media::availability(size_t frame) const noexcept {
  if (frame>=frames()) return PlaybackAvailability::EndOfStream;
  const auto value=terminal.load();
  if (terminalGeneration.load()==retryGeneration.load() && value!=SIZE_MAX && (value>>2)==frame/chunk)
    return static_cast<PlaybackAvailability>(value&3);
  return PlaybackAvailability::Buffering;
}

void Media::retry() noexcept {
  terminal.store(SIZE_MAX);
  retryGeneration.fetch_add(1);
}
}

