#include <QTimer>
#include <chrono>
#include "android_saf.hpp"
#include "local_music_discovery.hpp"
#include "audio_device_policy.hpp"
#include "mic_input_adapter.hpp"
#include "track_profile.hpp"
#include "overview.hpp"
#include <QDirIterator>
#include <QJsonDocument>
#include "studio_backend.hpp"
#include "startup_trace.hpp"
#include "recording_export.hpp"

#include <QAudioFormat>
#include <QPointer>
#include <QCoreApplication>
#include <QGuiApplication>
#ifdef Q_OS_ANDROID
#include <QPermissions>
#endif
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace djfila {

// ============================================================================
// Pull-mode QIODevice bridging QAudioSink directly to djfila::AudioEngine
// ============================================================================
EngineAudioIoDevice::EngineAudioIoDevice(
    AudioEngine* engine,
    SoundcheckEngine* soundcheck,
    MultitrackWavRecorder* recorder,
    SoundboardEngine* soundboard,
    QObject* parent)
    : QIODevice(parent), engine_(engine), soundcheck_(soundcheck), recorder_(recorder), soundboard_(soundboard) {
  outL_.assign(2048, 0.0f);
  outR_.assign(2048, 0.0f);
  hpL_.assign(2048, 0.0f);
  hpR_.assign(2048, 0.0f);
  musL_.assign(2048, 0.0f);
  musR_.assign(2048, 0.0f);
  micL_.assign(2048, 0.0f);
  micR_.assign(2048, 0.0f);
  sbL_.assign(2048, 0.0f);
  sbR_.assign(2048, 0.0f);
  micScratch_.assign(2048, 0.0f);
  for (auto& pair:routePair_) pair.store(0,std::memory_order_relaxed);
}

void EngineAudioIoDevice::startStream(int frames,int channels,int sampleRate,DevicePcm sampleFormat,int transportFrames) {
  channels_=std::clamp(channels/2,1,4)*2;
  const int physicalChannels = channels == 1 ? 1 : channels_;
  blockFrames_=std::clamp(frames,1,512);
  transportFrames_=std::clamp(transportFrames,0,int(kMaxTransportFrames));
  if (!outputAdapter_.configure(sampleRate,channels_,physicalChannels,sampleFormat,blockFrames_)) return;
  // Per-stream refill cadence. Reset only after stopping the sink.
  lastRefill_={}; lastRefillFrames_=0;
  lateRefills.store(0,std::memory_order_relaxed);
  maxRefillGapMicros.store(0,std::memory_order_relaxed);
  refillFrames.store(0,std::memory_order_relaxed);
  for (int i = 0; i < 4; ++i) {
    routePair_[i].store((std::uint64_t(i==0?1:0)<<32)|std::bit_cast<std::uint32_t>(i==0?1.f:0.f),std::memory_order_relaxed);
  }
  if (!isOpen()) open(QIODevice::ReadOnly|QIODevice::Unbuffered);
}

bool EngineAudioIoDevice::setPair(int pair,int bus,float level) {
  if (pair<0 || pair>=channels_/2 || bus<0 || bus>channels_/2 ||
      !std::isfinite(level) || level<0 || level>1) return false;
  // Lock-free atomic pair routing update: never blocks or mutes audio callback.
  routePair_[pair].store((std::uint64_t(bus)<<32)|std::bit_cast<std::uint32_t>(level),std::memory_order_release);
  return true;
}

int EngineAudioIoDevice::routeBus(int pair) const {
  return pair>=0 && pair<channels_/2 ? int(routePair_[pair].load(std::memory_order_acquire)>>32) : 0;
}

float EngineAudioIoDevice::routeLevel(int pair) const {
  return pair>=0 && pair<channels_/2 ? std::bit_cast<float>(std::uint32_t(routePair_[pair].load(std::memory_order_acquire))) : 0.f;
}

bool EngineAudioIoDevice::hasRoute(int bus) const {
  if (!isOpen()) return false;
  for (int pair=0;pair<channels_/2;++pair)
    if (routeBus(pair)==bus && routeLevel(pair)>0.f) return true;
  return false;
}

bool EngineAudioIoDevice::hasIndependentCueRoute() const {
  return outputAdapter_.channels()>=4 && hasRoute(1) && hasRoute(2);
}

bool EngineAudioIoDevice::hasSplitCueRoute() const {
  return outputAdapter_.channels()==2 && hasRoute(1) && splitCueOutput_.load(std::memory_order_relaxed);
}

void EngineAudioIoDevice::setRealtimeActive(bool active) {
  // The caller owns sink lifecycle: start before callbacks; stop after sink->stop().
  if (engine_) {
    if (!active) controlPlane_.drain(*engine_,RealtimeControlPlane::kCapacity);
    uiSnapshot_=RealtimeControlPlane::capture(*engine_);controlPlane_.publish(*engine_);
  }
  realtimeActive_.store(active,std::memory_order_release);
}
bool EngineAudioIoDevice::submitControl(const AudioControlCommand& cmd) {
  if (!engine_ || !RealtimeControlPlane::valid(cmd)) return false;
  if (realtimeActive_.load(std::memory_order_acquire)) return controlPlane_.submit(cmd);
  controlPlane_.apply(*engine_,cmd);
  controlPlane_.publish(*engine_);
  splitCueOutput_.store(controlPlane_.splitCueEnabled(),std::memory_order_relaxed);
  return true;
}
RealtimeEngineSnapshot EngineAudioIoDevice::engineSnapshot() const noexcept {
  if(!engine_) return {};
  if (!realtimeActive_.load(std::memory_order_acquire)) return RealtimeControlPlane::capture(*engine_);
  // Only the one Qt control thread reads this fallback cache.
  controlPlane_.read(uiSnapshot_);
  return uiSnapshot_;
}
void EngineAudioIoDevice::stopStream() {
  while(processing_.test_and_set())std::this_thread::yield();
  setRealtimeActive(false);
  controlPlane_.clearPending();
  if (isOpen()) close();
  processing_.clear();
}

void EngineAudioIoDevice::pushLiveMicBlock(const float* samples, std::size_t n) {
  if (samples && n && inputActive.load(std::memory_order_acquire)) {
    const auto accepted=micInRing_.push(samples,n);
    if (accepted<n) inputDrops.fetch_add(n-accepted,std::memory_order_relaxed);
  }
}

qint64 EngineAudioIoDevice::readData(char* data, qint64 maxlen) {
  if (!engine_ || maxlen < outputAdapter_.frameBytes()) return 0;
  const std::size_t maxFrames = static_cast<std::size_t>(maxlen) / outputAdapter_.frameBytes();
  // A QIODevice short read is not automatically topped up. Qt Android's
  // OpenSL ES sink enqueues exactly the returned byte count; previously a
  // 1024-frame request received only 256 frames. Fill its requested packet
  // in bounded DSP sub-blocks via the adapter. Windows WASAPI likewise
  // needs full refills of its timer-driven transport queue.
  const std::size_t n = std::min(maxFrames,transportFrames_ ? kMaxTransportFrames : std::size_t(blockFrames_));
  const auto bytes = static_cast<qint64>(n*outputAdapter_.frameBytes());
  const auto started=std::chrono::steady_clock::now();
  if (transportFrames_) {
    // Measure transport cadence independently of DSP execution time:
    // a slow GUI/OS event loop can starve the sink even with cheap DSP.
    if (lastRefillFrames_) {
      const auto gap=std::chrono::duration_cast<std::chrono::microseconds>(started-lastRefill_).count();
#ifdef Q_OS_WIN
      // WASAPI may pull only the newly freed fraction of its output queue.
      const auto expected=std::max(lastRefillFrames_,std::size_t(transportFrames_))*1000000ULL/outputAdapter_.rate();
#else
      const auto expected=lastRefillFrames_*1000000ULL/outputAdapter_.rate();
#endif
      if (gap>0) {
        const auto micros=static_cast<std::uint64_t>(gap);
        if (micros>maxRefillGapMicros.load(std::memory_order_relaxed))
          maxRefillGapMicros.store(micros,std::memory_order_relaxed);
        if (micros>2*expected+2000) ++lateRefills;
      }
    }
    lastRefill_=started;
    lastRefillFrames_=n;
    refillFrames.fetch_add(n,std::memory_order_relaxed);
  }
  if (processing_.test_and_set()) {
    ++editConflicts;
    outputAdapter_.silence(data,n);
    return bytes;
  }
  struct Release { std::atomic_flag& flag; ~Release() { flag.clear(); } } release{processing_};
  outputAdapter_.render(data,n,[this](float* dst,std::size_t frames) { renderFloatFrames(dst,frames); });
  const auto elapsed=std::chrono::steady_clock::now()-started;
  const auto budget=std::chrono::nanoseconds(n*1000000000ULL/outputAdapter_.rate());
  if (elapsed>budget) ++callbackMisses;
  if (elapsed>budget*4/5) ++slowCallbacks;
  return bytes;
}

void EngineAudioIoDevice::renderFloatFrames(float* data,std::size_t n) noexcept {
  const auto recordToken=recorder_?recorder_->captureToken():RecorderAdmission::kClosed;
  controlPlane_.drain(*engine_);
  splitCueOutput_.store(controlPlane_.splitCueEnabled(),std::memory_order_relaxed);
  // Pop live mic input if available (never blocks)
  const bool liveInput=inputActive.load(std::memory_order_acquire);
  const std::size_t gotMic = liveInput ? micInRing_.pop(micScratch_.data(),n) : 0;
  if (liveInput && gotMic<n) inputStarved+=n-gotMic;
  if (gotMic < n) std::fill(micScratch_.begin() + gotMic, micScratch_.begin() + n, 0.0f);
  const float* micPtr = gotMic > 0 && inputActive.load(std::memory_order_acquire) ? micScratch_.data() : nullptr;

  EngineOutputs outs;
  outs.masterL = outL_.data();
  outs.masterR = outR_.data();
  outs.headphoneL = hpL_.data();
  outs.headphoneR = hpR_.data();
  if (channels_>=6) { outs.boothL=boothL_.data(); outs.boothR=boothR_.data(); }
  if (channels_>=8) { outs.stageL=stageL_.data(); outs.stageR=stageR_.data(); }
  outs.musicBusL = musL_.data();
  outs.musicBusR = musR_.data();
  outs.micBusL = micL_.data();
  outs.micBusR = micR_.data();

  const float* sbPtrL = nullptr;
  const float* sbPtrR = nullptr;
  if (soundboard_ && soundboard_->anyActive()) {
    soundboard_->render(sbL_.data(), sbR_.data(), n);
    sbPtrL = sbL_.data();
    sbPtrR = sbR_.data();
  }

  engine_->process(micPtr ? &micPtr : nullptr, micPtr ? 1 : 0, sbPtrL, sbPtrR, nullptr, nullptr, outs, n);
  if (soundcheck_) soundcheck_->renderTestTone(outs, engine_->hardwareCapabilities(), n);
  controlPlane_.publish(*engine_);

  // Publish lock-free mic telemetry snapshot for UI meter polling.
  const auto& m0 = engine_->mic(0);
  micInPeak_.store(m0.inputPeak, std::memory_order_relaxed);
  micOutPeak_.store(m0.outputPeak, std::memory_order_relaxed);
  micClipped_.store(m0.inputClipped, std::memory_order_relaxed);
  micMuted_.store(m0.mute, std::memory_order_relaxed);
  micFeedbackHz_.store(m0.feedback.feedbackDetected() ? m0.feedback.detectedFrequency() : 0.0f, std::memory_order_relaxed);

  if (recorder_ && !(recordToken&RecorderAdmission::kClosed)) {
    const RecorderStereoBlock stems[]={{outL_.data(),outR_.data()},
      {musL_.data(),musR_.data()},{micL_.data(),micR_.data()}};
    recorder_->pushStereoBatch(recordToken,stems,3,n);
  }

  const float* buses[][2]={{nullptr,nullptr},{outL_.data(),outR_.data()},
    {hpL_.data(),hpR_.data()},{boothL_.data(),boothR_.data()},{stageL_.data(),stageR_.data()}};
  for (int pair=0;pair<channels_/2;++pair) {
    const auto packed=routePair_[pair].load(std::memory_order_acquire);
    int bus=int(packed>>32);
    // The engine produces the master-L / cue-R split on its headphone bus.
    // Explicit stereo split-cue mode must actually send that bus to the sink.
    if (channels_==2 && outputAdapter_.channels()==2 && bus==1 &&
        splitCueOutput_.load(std::memory_order_relaxed)) bus=2;
    const float level=std::bit_cast<float>(std::uint32_t(packed));
    for (size_t i=0;i<n;++i) {
      float sample[2]{};
      if (bus) for (int side=0;side<2;++side)
        sample[side]=std::clamp(buses[bus][side][i]*level,-1.f,1.f);
      data[i*channels_+pair*2]=sample[0];
      data[i*channels_+pair*2+1]=sample[1];
    }
  }
}

qint64 EngineAudioIoDevice::writeData(const char*, qint64) { return 0; }

// ============================================================================
// Single Authoritative StudioBackend QObject
// ============================================================================
static std::string databaseFile() {
  QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  dir.mkpath(".");
  return dir.filePath("djfila_smart.sqlite").toStdString();
}

StudioBackend::StudioBackend(QObject* parent)
    : QObject(parent), smart_(databaseFile()),
      audioIo_(&engine_, &soundcheck_, &recorder_, &soundboard_, this),
      link_(QString::fromStdString(databaseFile()), QString(), this),
      settings_(QStringLiteral("DjFila"), QStringLiteral("Studio")) {
  phantomStartupTrace("backend: members constructed");
  // A dial can deliver a native move for every touch sample. Rate updates
  // enter the realtime queue immediately, but the broad changed() signal is
  // consumed by unrelated QML workspaces. Bound that synchronous fan-out to
  // one trailing update per 34 ms, preserving all other discrete notifications.
  tempoChangedTimer_=new QTimer(this);
  tempoChangedTimer_->setSingleShot(true);
  tempoChangedTimer_->setTimerType(Qt::PreciseTimer);
  tempoChangedTimer_->setInterval(34);
  connect(tempoChangedTimer_,&QTimer::timeout,this,&StudioBackend::changed);
  pool_.setMaxThreadCount(2);
  indexer_.setMaxThreadCount(1);
#ifdef Q_OS_ANDROID
  // Waveform/index scanning is opportunistic, not a playback deadline.
  indexer_.setThreadPriority(QThread::LowPriority);
#endif
  QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  dir.mkpath(".");
  if (sqlite3_open(dir.filePath("djfila_smart.sqlite").toUtf8(), &catalog_)==SQLITE_OK) {
    sqlite3_busy_timeout(catalog_,1000);
    sqlite3_exec(catalog_,"PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;",nullptr,nullptr,nullptr);
    sqlite3_exec(catalog_,"CREATE TABLE IF NOT EXISTS library_v1(path TEXT PRIMARY KEY, data TEXT NOT NULL)",nullptr,nullptr,nullptr);
    sqlite3_exec(catalog_,"CREATE TABLE IF NOT EXISTS performance_v1(id INTEGER PRIMARY KEY,path TEXT NOT NULL,title TEXT NOT NULL,played_ms INTEGER NOT NULL);"
      "CREATE INDEX IF NOT EXISTS performance_path ON performance_v1(path);"
      "CREATE TABLE IF NOT EXISTS smart_playlists_v1(name TEXT PRIMARY KEY,filters TEXT NOT NULL);"
      "CREATE TABLE IF NOT EXISTS concert_scenes_v1(name TEXT PRIMARY KEY,data TEXT NOT NULL)",nullptr,nullptr,nullptr);
    sqlite3_stmt* stmt{};
    if (sqlite3_prepare_v2(catalog_,"SELECT data FROM library_v1 ORDER BY path",-1,&stmt,nullptr)==SQLITE_OK) {
      while (sqlite3_step(stmt)==SQLITE_ROW) {
        auto entry=QJsonDocument::fromJson(reinterpret_cast<const char*>(sqlite3_column_text(stmt,0))).toVariant().toMap();
        const QString storedPath=entry["path"].toString();
        const bool localCopy=QFileInfo(entry.value("localCopy").toString()).isFile();
        const bool discovered=entry.value("sourceKind").toString()==QLatin1String("mediastore") &&
            isMusicSourceUri(entry.value("sourceUri").toString());
        // Do not block startup querying each provider item. A fresh scan or
        // explicit deck load validates the live URI. Permission loss is not deletion.
        entry["exists"]=localCopy || (discovered
            ? musicPermissionState()==1 && entry.value("exists",true).toBool()
            : QFileInfo::exists(storedPath));
        library_.append(entry);
      }
    }
    sqlite3_finalize(stmt);
  }
  auto* mixTimer=new QTimer(this);
  connect(mixTimer,&QTimer::timeout,this,&StudioBackend::tickAutomix);
  mixTimer->start(40);
  auto* protection=new QTimer(this);
  connect(protection,&QTimer::timeout,this,[this] {
    quint64 pressure=audioIo_.slowCallbacks.load()+audioIo_.editConflicts.load()+audioIo_.inputDrops.load()+sinkUnderruns_+audioIo_.lateRefills.load();
#ifdef Q_OS_WIN
    if(audioSink_) pressure+=audioSink_->underruns();
#endif
    for (auto& src:sources_) if (src) pressure+=src->stalls.load();
    const auto snapshot=audioIo_.engineSnapshot();
    if(pendingControlRecovery_ && (snapshot.rejectedHandled>=pendingControlRecovery_ || !audioSink_)) {
      // Restore UI shadow values from the render owner after overflow discarded commands.
      mixerValues_[0]=snapshot.crossfade;mixerValues_[1]=snapshot.masterGain;
      curveIdx_=snapshot.curve;splitCue_=snapshot.splitCue;cueMix_=snapshot.cueBlend;
      for(int i=0;i<4;++i) {
        const auto& d=snapshot.decks[i];
        mixerValues_[2+4*i]=d.volume;mixerValues_[3+4*i]=1.+d.eqLowDb/18.;
        mixerValues_[4+4*i]=1.+d.eqMidDb/18.;mixerValues_[5+4*i]=1.+d.eqHighDb/18.;
      }
      pendingControlRecovery_=0;emit safetyChanged();emit changed();
    }
    for(int i=0;i<4;++i) {
      const bool failed=snapshot.decks[i].decodeStatus==PlaybackAvailability::Failed;
      if(failed && !reportedDecodeFailure_[i]) {
        if(previewDeck_==i) stopTransitionPreview();
        emit problem(QStringLiteral("Deck %1 stopped: audio decode failed. Press Play to retry or load another track.").arg(QChar('A'+i)));
      }
      reportedDecodeFailure_[i]=failed;
    }
    if (pressure>lastPressure_) cooldownTicks_=20;
    else if (cooldownTicks_>0) --cooldownTicks_;
    lastPressure_=pressure;
    pauseIndex_=platformBackground_ || concertMode_ || cooldownTicks_>0 || recorder_.active();
    if (!pauseIndex_) for (int id=0;id<4;++id) {
      maybeScheduleOverview(id);
      maybeScheduleTempoRefinement(id);
    }
  });
  protection->start(250);
  // Release a local momentary cue even if the QML control loses its grab.
  connect(qGuiApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
    if (state!=Qt::ApplicationActive) releaseTransportCues();
    link_.notifyApplicationState(state == Qt::ApplicationActive);
  });
  // Default mixer values: 0=crossfade(0.5), 1=master(0.8), 2+4*d={vol,low,mid,high}
  mixerValues_.fill(1.0);
  mixerValues_[0] = 0.5;
  mixerValues_[1] = 0.8;
  for (int d = 0; d < 4; ++d) mixerValues_[2 + d * 4] = 0.85;

  phantomStartupTrace("backend: preparing native audio engine");
  engine_.prepare(48000.0, AudioOutputAdapter::kMaxBlock);
  phantomStartupTrace("backend: native audio engine prepared");
  soundcheck_.prepare(48000.0);
  soundboard_.prepare(48000.0);
  engine_.setMasterGain(0.8f);
  engine_.setCrossfader(0.5f, CrossfaderCurve::Smooth);

  phantomStartupTrace("backend: enumerating audio devices");
  refreshAudioDevices();
  phantomStartupTrace("backend: audio devices enumerated");
  connect(&mediaDevices_, &QMediaDevices::audioOutputsChanged, this, &StudioBackend::refreshAudioDevices);
  connect(&mediaDevices_, &QMediaDevices::audioInputsChanged, this, &StudioBackend::refreshAudioDevices);

#ifdef Q_OS_ANDROID
  auto* platformAudioEvents = new QTimer(this);
  connect(platformAudioEvents, &QTimer::timeout, this, [this] {
    const int events=PlatformAudioSession::takeInterruptionEvents();
    if (PlatformAudioSession::takePlaybackStopRequest()) {
      interruptPlatformAudio(QStringLiteral("Android playback stopped. Press Play to resume."));
      return;
    }
    // The transport snapshot is authoritative; never keep an idle FGS alive.
    const auto snapshot=audioIo_.engineSnapshot();
    bool playing=false;
    for (const auto& deck:snapshot.decks) playing |= deck.playing && !deck.transportCueHeld;
    if (backgroundPlaybackRequested_) {
      if (playing) backgroundIdleTicks_=0;
      else if (++backgroundIdleTicks_ >= 12) {
        backgroundPlaybackRequested_=false;
        PlatformAudioSession::endBackgroundPlayback();
        if (platformBackground_) interruptPlatformAudio(QStringLiteral("Playback finished."));
      }
      if (platformBackground_ && !PlatformAudioSession::backgroundPlaybackActive())
        interruptPlatformAudio(QStringLiteral("Android background playback unavailable. Press Play to resume."));
    }
    if (events & 2) interruptPlatformAudio(QStringLiteral("Headphones disconnected. Playback stopped to protect the master output."));
    else if (events & 1) interruptPlatformAudio(QStringLiteral("Android audio focus lost. Resume playback when ready."));
  });
  platformAudioEvents->start(25);
  connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
    platformBackground_=state==Qt::ApplicationSuspended || state==Qt::ApplicationHidden;
    if (!platformBackground_) return;
    if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: application suspended"));
    // Media playback permission is not permission to capture in the background.
    pauseIndex_=true;
    if (audioSource_) { setEmergencyMicMute(true); enableMicrophone(false); }
    if (recorder_.active()) stopMultitrackRecording();
    soundcheck_.stopTestTone();
    stopAllSamples();
    if (previewDeck_>=0) stopTransitionPreview();
    // Never transfer local playback to a controller or reopen a sink here.
    if (!backgroundPlaybackRequested_ || !PlatformAudioSession::backgroundPlaybackActive())
      interruptPlatformAudio(QStringLiteral("Android background playback unavailable. Press Play to resume."));
  });
  PlatformAudioSession::setKeepScreenOn(screenValue(QStringLiteral("awake"), false).toBool());
#endif

  connect(qGuiApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state){
    if(state==Qt::ApplicationSuspended || state==Qt::ApplicationHidden) {
      releaseMidiJogs();
      for(int i=0;i<4;++i)submitControl({AudioControlOp::PadFxReset,i});
    }
  });

  // Embedded local Phantom Link networking callbacks (never blocks real-time audio thread)
  connect(&link_, &PhantomLinkService::stateChanged, this, [this]() {
    emit linkUpdated();
    if (link_.status().value("role") == QLatin1String("host") && !link_.connectedControllers().isEmpty()) {
      link_.publishHostStateSnapshot(buildLinkSnapshot());
    }
  });
  connect(&link_, &PhantomLinkService::discoveredChanged, this, &StudioBackend::linkUpdated);
  connect(&link_, &PhantomLinkService::peersChanged, this, [this]() {
    emit linkUpdated();
    if (link_.status().value("role") == QLatin1String("host") && !link_.connectedControllers().isEmpty()) {
      link_.publishHostStateSnapshot(buildLinkSnapshot());
    }
  });
  connect(&link_, &PhantomLinkService::remoteStateReceived, this, [this](const QVariantMap&) { emit linkUpdated(); });
  connect(&link_, &PhantomLinkService::remoteLibraryReceived, this, [this](const QVariantList&, int) {
    emit linkRemoteLibraryUpdated();
    emit linkUpdated();
  });
  connect(&link_, &PhantomLinkService::transferCompleted, this, &StudioBackend::linkTransferDone);
  phantomStartupTrace("backend: initializing MIDI");
  initMidi();
  phantomStartupTrace("backend: MIDI initialized");
  connect(&link_, &PhantomLinkService::linkNotice, this, &StudioBackend::problem);
  connect(&link_, &PhantomLinkService::hostRemoteCommand, this, [this](const QString&, const QVariantMap& cmd) {
    // Deck Echo stays local-only until its Link contract is verified.
    if (cmd.value("op").toString()==QLatin1String("echo") || cmd.value("op").toString()==QLatin1String("padFx")) return;
    perform(cmd);
  });
  connect(&link_, &PhantomLinkService::hostRemoteJog, this, [this](const QString&, int deckIdx, bool touching, double velocity, double bend) {
    if (deckIdx < 0 || deckIdx >= 4) return;
    submitManualControl({AudioControlOp::Scratch,deckIdx,velocity,bend,0,0,touching});
    emit changed();
  });
  connect(&link_, &PhantomLinkService::hostScratchForceRelease, this, [this](int deckIdx) {
    if (deckIdx < 0 || deckIdx >= 4) return;
    submitManualControl({AudioControlOp::Scratch,deckIdx,0,0,0,0,false});
    emit changed();
  });
  connect(&link_, &PhantomLinkService::hostLibraryRequested, this, [this](const QString& deviceId, const QString& query, int offset, int limit) {
    const QString q = query.trimmed().toLower();
    QVariantList matched;
    for (const auto& item : library_) {
      const auto row = item.toMap();
      if (!q.isEmpty()) {
        const QString hay = (row.value("name").toString() + " " + row.value("artist").toString() + " " +
                             row.value("album").toString() + " " + row.value("genre").toString() + " " +
                             row.value("playlist").toString()).toLower();
        if (!hay.contains(q)) continue;
      }
      matched.append(QVariantMap{
        {"path", row.value("path")},
        {"name", row.value("name")},
        {"artist", row.value("artist")},
        {"album", row.value("album")},
        {"bpm", row.value("bpm")},
        {"key", row.value("key")},
        {"duration", row.value("duration")},
        {"playlist", row.value("playlist")},
        {"cues", row.value("cues")},
        {"smallWave", row.value("smallWave")},
        {"cover", row.value("cover")},
        {"exists", row.value("exists")}
      });
    }
    const int total = matched.size();
    const int start = std::clamp(offset, 0, total);
    const int count = std::clamp(limit, 1, 200);
    QVariantList page;
    for (int i = start; i < std::min(total, start + count); ++i) page.append(matched[i]);
    link_.sendLibraryResponse(deviceId, {{"items", page}, {"total", total}, {"offset", start}});
  });
  connect(&link_, &PhantomLinkService::hostTrackLoadRequested, this, [this](const QString& deviceId, int deckIdx, const QString& canonicalPath) {
    // Only allow loading files registered in the host's local catalog (prevents arbitrary filesystem access).
    const bool inCatalog = std::any_of(library_.begin(), library_.end(), [&](const QVariant& item) {
      return item.toMap().value("path").toString() == canonicalPath;
    });
    if (!inCatalog) {
      link_.sendTransferReply(deviceId, canonicalPath, false, QStringLiteral("Track is not in host music library"));
      return;
    }
    openTrack(deckIdx, canonicalPath);
  });
  connect(&link_, &PhantomLinkService::hostTransferRequested, this, [this](const QString& deviceId, const QString& canonicalPath) {
    // Validate strictly against the host's SQLite music catalog and prevent path traversal.
    const bool inCatalog = std::any_of(library_.begin(), library_.end(), [&](const QVariant& item) {
      const auto m = item.toMap();
      return m.value("path").toString() == canonicalPath && QFileInfo::exists(canonicalPath);
    });
    if (!inCatalog) {
      link_.sendTransferReply(deviceId, canonicalPath, false, QStringLiteral("Unauthorized path or track not in host library"));
      return;
    }
    link_.sendTransferReply(deviceId, canonicalPath, true, QString());
  });

  // Send updated track metadata, waveform and cover only when they actually change.
  // Small playhead/mixer deltas continue at the normal rate.
  auto publishTrackMetadata = [this](int) {
    if (link_.status().value("role") == QLatin1String("host")) {
      link_.publishHostStateSnapshot(buildLinkSnapshot());
    }
  };
  connect(this, &StudioBackend::loaded, this, publishTrackMetadata);
  connect(this, &StudioBackend::analysisReady, this, publishTrackMetadata);

  auto* linkDeltaTimer = new QTimer(this);
  connect(linkDeltaTimer, &QTimer::timeout, this, [this]() {
    if (link_.status().value("role") == QLatin1String("host") && !link_.connectedControllers().isEmpty()) {
      link_.publishHostStateDelta(buildLinkDelta());
    }
  });
  linkDeltaTimer->start(33);
}

StudioBackend::~StudioBackend() {
  phantomStartupTrace("backend: destructor begin");
  tempoChangedTimer_->stop();
  releaseTransportCues();
  checkpointRecovery();
  // Detach native callbacks before backend members begin shutting down.
  midi_.setControlCallback({});
  midi_.setLearnCallback({});
  midi_.setMonitorCallback({});
  midi_.setPlatformSendCallback({});
  midi_.closeAllDevices();
  for (auto& generation : generation_) ++generation; // Cancel queued imports before joining the workers.
  stopTransitionPreview();
  stopMultitrackRecording();
  enableMicrophone(false);
  backgroundPlaybackRequested_=false;
  PlatformAudioSession::endBackgroundPlayback();
  PlatformAudioSession::abandonAudioFocus();
  if (audioSink_) audioSink_->stop();
  audioIo_.stopStream();
  ++libraryScanGeneration_;
  cancelAndroidMusicScan();
  pauseIndex_=true; indexer_.clear(); indexer_.waitForDone();
  pool_.clear(); pool_.waitForDone();
  sqlite3_close(catalog_);
  phantomStartupTrace("backend: destructor body finished");
}

QString StudioBackend::buildIdentity() const { return QString::fromLatin1(PHANTOM_BUILD_ID_STRING); }
int StudioBackend::buildNumber() const { return PHANTOM_RECOVERY_BUILD_CODE; }

bool StudioBackend::outputActive() const {
  return audioSink_ && (audioSink_->state()==QtAudio::ActiveState || audioSink_->state()==QtAudio::IdleState);
}

void StudioBackend::stopOutput(const QString& reason) {
  // Stop the physical sink first, so no stale audio is emitted while releasing
  // scratch / microphone / preview state. A different endpoint is never opened
  // automatically: a disconnected cue/headset must not spill into laptop speakers.
  if (audioSink_) {
    QObject::disconnect(audioSink_.get(),nullptr,this,nullptr);
    audioSink_->stop();
#ifdef Q_OS_WIN
    sinkUnderruns_+=audioSink_->underruns();
#endif
    audioSink_.reset();
  }
  releaseTransportCues();
  audioIo_.stopStream();
  if (audioSource_) {
    setEmergencyMicMute(true);
    enableMicrophone(false);
  }
  stopTransitionPreview();
  if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: audio stopped"));
  if (automix_) endAutomix(reason);
  stopAllSamples();
  for (int i=0;i<4;++i) {
    auto& d=engine_.deck(i);
    d.playing=false;
    d.transportCueDown=false;d.transportCueHeld=false;
    d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.backJumpGain=1.f;++d.transportRevision;
    engine_.setDeckScratch(i,false,0.f);
  }
  if (recorder_.active()) stopMultitrackRecording();
  backgroundPlaybackRequested_=false;
  PlatformAudioSession::endBackgroundPlayback();
  PlatformAudioSession::abandonAudioFocus();
  outputError_=reason;
  refreshAudioDevices();
  if (!reason.isEmpty()) emit problem(reason);
}

int StudioBackend::defaultOutputIndex() const {
  std::vector<AudioOutputCandidate> options;
  options.reserve(static_cast<std::size_t>(outputList_.size()));
  for (const auto& d:outputList_)
    options.push_back({d.id().toStdString(),d.description().toStdString()});
  return defaultMediaOutputIndex(options,QMediaDevices::defaultAudioOutput().id().toStdString(),
      PlatformAudioSession::preferredMediaOutputId().toStdString(),PlatformAudioSession::isAndroidPlatform());
}

void StudioBackend::refreshAudioDevices() {
  outputList_ = QMediaDevices::audioOutputs();
  inputList_ = QMediaDevices::audioInputs();

  HardwareCapabilities caps;
  caps.backend = AudioBackendType::OfflineTest;
  if (audioSource_ && std::none_of(inputList_.begin(),inputList_.end(),[this](auto& d){return d.id()==inputId_;})) {
    setEmergencyMicMute(true);
    enableMicrophone(false);
    emit problem("Input disconnected. Confirm the microphone route before reconnecting.");
  }
  if (audioSink_) {
    const auto it=std::find_if(outputList_.begin(),outputList_.end(),[this](auto& d){return d.id()==outputId_;});
    if (it==outputList_.end()) {
      const auto reason=QStringLiteral("Output disconnected. Select an output in Diagnostics to resume.");
      if (PlatformAudioSession::isAndroidPlatform()) interruptPlatformAudio(reason);
      else stopOutput(reason);
      return;
    } else activeOutputIdx_=int(it-outputList_.begin());
  } else if (!outputList_.isEmpty()) {
    const auto it=std::find_if(outputList_.begin(),outputList_.end(),[this](auto& d){return d.id()==outputId_;});
    if (it!=outputList_.end()) activeOutputIdx_=int(it-outputList_.begin());
    else {
      activeOutputIdx_=defaultOutputIndex();
    }
  }
  if (audioSink_ && !outputList_.isEmpty()) {
    const auto& dev = outputList_[activeOutputIdx_];
    caps.outputDeviceName = dev.description().toStdString();
    caps.physicalOutputChannels = audioIo_.channels();
    caps.supportedSampleRates = {static_cast<double>(audioSink_->format().sampleRate())};
  } else {
    caps.outputDeviceName = "No active audio output";
    caps.physicalOutputChannels = 0;
    caps.supportedSampleRates.clear();
  }
  if (!inputList_.isEmpty()) {
    auto selected=std::find_if(inputList_.begin(),inputList_.end(),[this](auto& d){return d.id()==inputId_;});
    caps.inputDeviceName = (audioSource_ && selected!=inputList_.end() ? *selected : inputList_.first()).description().toStdString();
    caps.physicalInputChannels = std::min(1, inputList_[0].maximumChannelCount());
  } else {
    caps.inputDeviceName = "No Microphone Detected";
    caps.physicalInputChannels = 0;
  }
  audioIo_.beginDeckChange();
  engine_.setHardwareCapabilities(caps);
  audioIo_.endDeckChange();
  emit changed();
}

void StudioBackend::setConcertMode(bool on) {
  if (concertMode_ == on) return;
  // Switching DJ Mode <-> Concert Mode NEVER stops playback or recreates the audio device.
  if (on && ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: Concert Mode"));
  if (on && automix_) endAutomix("Concert Mode");
  if (on) {releaseMidiJogs();releaseTransportCues();for(int i=0;i<4;++i)submitControl({AudioControlOp::PadFxReset,i});}
  concertMode_ = on;
  pauseIndex_=platformBackground_ || on || cooldownTicks_>0 || recorder_.active();
  emit modeChanged();
}

void StudioBackend::setStageView(bool on) {
  if (stageView_ == on) return;
  if (on && ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: Stage View"));
  if (on) {releaseMidiJogs();releaseTransportCues();for(int i=0;i<4;++i)submitControl({AudioControlOp::PadFxReset,i});}
  stageView_ = on;
  emit modeChanged();
}

void StudioBackend::setControlsLocked(bool on) {
  if (controlsLocked_ == on) return;
  if (on && ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: controls locked"));
  if (on) {releaseMidiJogs();releaseTransportCues();for(int i=0;i<4;++i)submitControl({AudioControlOp::PadFxReset,i});}
  controlsLocked_ = on;
  emit safetyChanged();
}

void StudioBackend::setSafeMode(bool on) {
  if (on && ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: Safe Mode"));
  engine_.setSafeMode(on);
  emit safetyChanged();
  emit concertUpdated();
}

void StudioBackend::setEmergencyMicMute(bool on) {
  engine_.setEmergencyMicMute(on);
  emit safetyChanged();
  emit concertUpdated();
}

QVariant StudioBackend::screenValue(const QString& key, const QVariant& fallback) const {
  return settings_.value(QStringLiteral("screen/") + key, fallback);
}

void StudioBackend::setScreenValue(const QString& key, const QVariant& value) {
  settings_.setValue(QStringLiteral("screen/") + key, value);
}

void StudioBackend::setAutomix(bool on) {
  if (on) startDeckTransition();
  else {
    if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: manual control"));
    endAutomix("Manual control");
  }
}

void StudioBackend::setSplitCue(bool on) {
  if (on && audioSink_ && audioIo_.channels()!=2) {
    emit problem(QStringLiteral("Split Cue requires a stereo output. Use a separate headphone pair on multichannel hardware."));
    return;
  }
  if (!on && previewDeck_>=0) stopTransitionPreview();
  if(!submitControl({AudioControlOp::SplitCue,0,cueMix_,0,0,0,on})) return;
  splitCue_ = on;
  emit changed();
}

void StudioBackend::setCueMix(double v) {
  const double next=std::clamp(v,0.,1.);
  if(!submitControl({AudioControlOp::SplitCue,0,next,0,0,0,splitCue_}))return;
  cueMix_=next;
  emit changed();
}

void StudioBackend::setCurve(int idx) {
  ghostManualActivity();
  if(automix_)endAutomix("Manual crossfader control");
  curveIdx_ = std::clamp(idx, 0, 2);
  const auto c = curveIdx_ == 0 ? CrossfaderCurve::Linear
               : (curveIdx_ == 2 ? CrossfaderCurve::Sharp : CrossfaderCurve::Smooth);
  submitControl({AudioControlOp::Crossfade,0,mixerValues_[0],double(c)});
  emit changed();
}

QVariantList StudioBackend::libraryEntries() const {
  return library_;
}

void StudioBackend::updateTrack(const QString& path,const QString& field,const QVariant& value) {
  for (auto& row:library_) {
    auto entry=row.toMap();
    if (entry["path"]!=path) continue;
    if (field=="rating") entry[field]=std::clamp(value.toInt(),0,5);
    else if (field=="playlist") entry[field]=value.toString().trimmed().left(100);
    else if (field=="play") {
      entry["lastPlayed"]=QDateTime::currentMSecsSinceEpoch();
      entry["plays"]=entry["plays"].toLongLong()+1;
    } else return;
    if (field=="play") {
      if (!catalog_ || sqlite3_exec(catalog_,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) {
        emit problem("Could not save this play to history.");
        return;
      }
      sqlite3_stmt* statement{};
      bool ok=sqlite3_prepare_v2(catalog_,"INSERT INTO performance_v1(path,title,played_ms) VALUES(?,?,?)",-1,&statement,nullptr)==SQLITE_OK;
      if (ok) {
        sqlite3_bind_text(statement,1,path.toUtf8(),-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(statement,2,entry["name"].toString().toUtf8(),-1,SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement,3,entry["lastPlayed"].toLongLong());
        ok=sqlite3_step(statement)==SQLITE_DONE;
      }
      sqlite3_finalize(statement);
      if (!ok || !saveEntry(entry) || sqlite3_exec(catalog_,"COMMIT",nullptr,nullptr,nullptr)!=SQLITE_OK) {
        sqlite3_exec(catalog_,"ROLLBACK",nullptr,nullptr,nullptr);
        emit problem("History write failed.");
        return;
      }
    } else if (!saveEntry(entry)) return;
    row=entry;
    emit catalogChanged();
    return;
  }
}

void StudioBackend::toggleFavorite(const QString& path) {
  for (auto& item : library_) {
    auto map = item.toMap();
    if (map.value(QStringLiteral("path")).toString() == path) {
      map[QStringLiteral("favorite")] = !map.value(QStringLiteral("favorite")).toBool();
      item = map;
      saveEntry(map);
      break;
    }
  }
  emit changed();
}

void StudioBackend::rebuildWaveSummary(int deckIdx) {
  const auto& d = engine_.deck(static_cast<std::size_t>(deckIdx));
  const std::size_t n = d.audioL.size();
  if (!n) {
    deckMeta_[deckIdx].waveSummary.clear();
    deckMeta_[deckIdx].waveFrameCount=0;
    deckMeta_[deckIdx].smallWave.clear();
    ++deckMeta_[deckIdx].mediaRevision;
    return;
  }
  const std::size_t bins = std::clamp<std::size_t>(n / 480, 1, 65536);
  QString out(static_cast<qsizetype>(bins), QChar(48));
  const bool hasRight = d.audioR.size() >= n;
  float low = 0.0f, mid = 0.0f;
  for (std::size_t i = 0; i < n; ++i) {
    const float l = d.audioL[i];
    const float r = hasRight ? d.audioR[i] : l;
    if (!std::isfinite(l) || !std::isfinite(r)) continue;
    const float mono = 0.5f * (l + r);
    const float peak = std::max(std::abs(l), std::abs(r));
    const float x = (std::abs(mono) < 0.25f * peak) ? (std::abs(l) >= std::abs(r) ? l : r) : mono;
    low += 0.028f * (x - low);
    mid += 0.33f * (x - mid);
    const float a = std::abs(low), b = std::abs(mid - low), c = std::abs(x - mid);
    const int band = (a > b && a > c) ? 0 : (b > c ? 1 : 2);
    const auto bin = std::min<qsizetype>(static_cast<qsizetype>(bins - 1),
        static_cast<qsizetype>((static_cast<std::uint64_t>(i) * static_cast<std::uint64_t>(bins)) / static_cast<std::uint64_t>(n)));
    const int amp = static_cast<int>(std::min(15.0f, peak * 22.0f));
    if (amp > ((out.at(bin).unicode() - 48) & 15)) {
      out[bin] = QChar(48 + 16 * band + amp);
    }
  }
  QString small;
  small.reserve((out.size() + 15) / 16);
  for (qsizetype i = 0; i < out.size(); i += 16) {
    QChar best(48);
    for (qsizetype j = i; j < std::min(i + 16, out.size()); ++j) {
      if (((out[j].unicode() - 48) & 15) > ((best.unicode() - 48) & 15)) best = out[j];
    }
    small.append(best);
  }
  deckMeta_[deckIdx].waveSummary = std::move(out);
  deckMeta_[deckIdx].waveFrameCount=n;
  deckMeta_[deckIdx].smallWave = std::move(small);
  ++deckMeta_[deckIdx].mediaRevision;
}

bool StudioBackend::saveEntry(const QVariantMap& entry) {
  sqlite3_stmt* stmt{};
  if (!catalog_ || sqlite3_prepare_v2(catalog_,"INSERT OR REPLACE INTO library_v1 VALUES(?,?)",-1,&stmt,nullptr)!=SQLITE_OK) {
    emit problem("Library unavailable");
    return false;
  }
  sqlite3_bind_text(stmt,1,entry["path"].toString().toUtf8(),-1,SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt,2,QJsonDocument::fromVariant(entry).toJson(QJsonDocument::Compact),-1,SQLITE_TRANSIENT);
  const bool saved=sqlite3_step(stmt)==SQLITE_DONE;
  sqlite3_finalize(stmt);
  if (!saved) emit problem("Library write failed");
  return saved;
}

void StudioBackend::saveCues(int id,const RealtimeDeckSnapshot* stateOverride) {
  for (auto& row:library_) {
    auto entry=row.toMap();
    if (entry["path"]!=deckMeta_[id].path) continue;
    QVariantList cues;
    for (auto v:deckMeta_[id].cues) cues.append(v);
    entry["cues"]=cues;
    const auto deck=stateOverride ? *stateOverride : deckSnapshot(id);
    entry["loopStart"]=deck.loopStart;
    entry["loopEnd"]=deck.loopEnd;
    entry["loopEnabled"]=deck.loopEnabled;
    row=entry;
    saveEntry(entry);
    break;
  }
}

bool StudioBackend::openTrack(int id, const QString& file) {
  return openTrackInternal(id,file,false);
}

bool StudioBackend::openTrackInternal(int id,const QString& file,bool explicitImport) {
  if (id<0 || id>=4 || linkClientRequested_ || link_.status().value("role") == QLatin1String("client")) return false;
  if (recoveryRestoring_ && !recoveryOpening_) cancelRecoveryRestore();
  if (!ghostInternalLoad_ && !mixInternalLoad_) ghostManualActivity();
  QVariantMap previous;
  for (const auto& item:library_) {
    const auto row=item.toMap();
    if (row.value("path").toString()==file) { previous=row;break; }
  }
  const bool android=PlatformAudioSession::isAndroidPlatform();
  const QString localCopy=previous.value("localCopy").toString();
  const bool usePrivateCopy=!explicitImport && android && QFileInfo(localCopy).isFile();
  const bool discovered=!explicitImport && android && !usePrivateCopy &&
      previous.value("sourceKind").toString()==QLatin1String("mediastore") &&
      isMusicSourceUri(previous.value("sourceUri").toString());
  const QString requestedSource=usePrivateCopy ? localCopy :
      (discovered ? previous.value("sourceUri").toString() : file);
  const bool safImport=android && requestedSource.startsWith(QLatin1String("content://"));
  QString displayName, resolveError;
  const QString resolved=safImport ? QString() : resolveMediaSourcePath(requestedSource,displayName,resolveError);
  if (!safImport && resolved.isEmpty()) {
    for (auto& row:library_) {
      auto entry=row.toMap();
      if (entry["path"]!=file) continue;
      entry["exists"]=false;
      row=entry;
      emit catalogChanged();
      break;
    }
    emit problem(resolveError.isEmpty() ? ("Local file unavailable: "+file) : resolveError);
    return false;
  }
  const auto librarySnapshot=library_;
  releaseMidiVciDeck(id);
  transportCue(id,false,cuePressToken_[id]);
  if (previewDeck_ == id) stopTransitionPreview();
  if (automix_ && !mixInternalLoad_ && id<2) endAutomix("Manual track load");
  auto gen=++generation_[id];
  openTrackPendingGeneration_[id]=gen;
  pool_.start([this,id,file,requestedSource,resolved,displayName,safImport,discovered,usePrivateCopy,
               previous,librarySnapshot,gen]() mutable {
    // Superseded jobs must not allocate decoder windows or copy a document.
    if (gen != generation_[id].load()) return;
    QString importError, sourceIdentity, catalogPath;
    QVariantMap sourceInfo;
    std::shared_ptr<QTemporaryDir> playbackSnapshot;
    QString path=resolved;
    if (discovered) {
      sourceInfo=androidMusicTrackInfo(requestedSource);
      if (sourceInfo.isEmpty()) {
        importError=QStringLiteral("Track unavailable or music access revoked. Refresh Find music.");
      } else {
        sourceIdentity=sourceInfo.value("sourceIdentity").toString();
        displayName=sourceInfo.value("sourceDisplayName").toString();
        catalogPath=file;
        const QString cacheRoot=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        const QString cache=QDir(cacheRoot).filePath("music-playback");
        if (!cacheRoot.isEmpty() && QDir().mkpath(cache))
          playbackSnapshot=std::make_shared<QTemporaryDir>(QDir(cache).filePath("track-XXXXXX"));
        if (playbackSnapshot) path=copyDiscoveredMusic(requestedSource,displayName,*playbackSnapshot,
             [this,id,gen]{ return gen!=generation_[id].load(); },importError);
        if (path.isEmpty() && importError.isEmpty())
          importError=QStringLiteral("Unable to prepare a local playback snapshot.");
      }
    } else if (safImport) {
      sourceIdentity=canonicalMusicUri(requestedSource);
      path=resolveMediaSourcePath(requestedSource,displayName,importError);
      // A manually imported MediaStore document shares the same library key as
      // discovery, but retains its durable copy and does not require broad
      // audio permission to reopen the copied file.
      if (isMusicSourceUri(sourceIdentity)) catalogPath=sourceIdentity;
      for (const auto& item:librarySnapshot) {
        const auto row=item.toMap();
        if (row.value("path").toString()==file ||
            row.value("sourceUri").toString()==requestedSource ||
            (!sourceIdentity.isEmpty() && row.value("sourceIdentity").toString()==sourceIdentity)) {
          catalogPath=row.value("path").toString();break;
        }
      }
    } else if (usePrivateCopy) {
      catalogPath=file;
      sourceIdentity=previous.value("sourceIdentity").toString();
      displayName=previous.value("sourceDisplayName",displayName).toString();
    }
    if (catalogPath.isEmpty()) catalogPath=path;
    if (gen != generation_[id].load()) return;
    if (path.isEmpty()) {
      QMetaObject::invokeMethod(this,[this,id,gen,file,sourceUnavailable=discovered && sourceInfo.isEmpty(),importError] {
        if (gen!=generation_[id]) return;
        openTrackPendingGeneration_[id]=0;
        ghostTrackLoaded(id,gen,false);
        if (sourceUnavailable) {
          for (auto& item:library_) {
            auto row=item.toMap();
            if (row.value("path").toString()!=file) continue;
            // Availability is not deletion. Preserve all playlists and cues.
            row["exists"]=false;
            if (saveEntry(row)) item=row;
            emit catalogChanged();break;
          }
        }
        if (mixLoading_==id) endAutomix("Queued track unavailable");
        recoveryLoaded(id,gen,false);
        emit problem(importError.isEmpty() ? QStringLiteral("Cannot import the selected audio document.") : importError);
      },Qt::QueuedConnection);
      return;
    }
    // Keep the ephemeral file alive through native playback and any queued
    // overview work; after the last Media reference leaves, QTemporaryDir
    // deletes it. Explicit imports use the previous durable SAF store.
    auto src=std::shared_ptr<Media>(new Media(path),[playbackSnapshot](Media* media){delete media;});
    bool ok=src->prepare();
    if (gen != generation_[id].load()) return;
    SmartAnalysisResult analysis;
    if (ok) {
      QFileInfo fi(path);
      const QString sig=discovered ? QStringLiteral("preview8-")+sourceInfo.value("indexSignature").toString()
          : QString("preview8-%1-%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
      analysis=smart_.analyzeSync(src->left,src->right,48000,catalogPath.toStdString(),displayName.toStdString(),sig.toStdString(),false,src->frames()/48000.);
    }
    if (gen != generation_[id].load()) return;
    QMetaObject::invokeMethod(this,[this,id,src,gen,ok,analysis,path,catalogPath,displayName,safImport,
                                      requestedSource,sourceIdentity,sourceInfo,discovered] {
      if (gen!=generation_[id]) return;
      const bool ghostLoad=ghostLoadDeck_==id && ghostLoadGeneration_==gen;
      openTrackPendingGeneration_[id]=0;
      if (linkClientRequested_ || link_.status().value("role") == QLatin1String("client")) return;
      if (!ghostMayInstallTrack(id,gen)) {ghostTrackLoaded(id,gen,false);return;}
      if (!ok) ghostTrackLoaded(id,gen,false);
      if (!ok && mixLoading_==id) endAutomix("Queued track unavailable");
      if (!ok) { recoveryLoaded(id,gen,false); emit problem("Decode failed. Check file and local FFmpeg tools: "+path); return; }
      releaseMidiVciDeck(id);
      transportCue(id,false,cuePressToken_[id]);
      audioIo_.beginDeckChange();
      // For an unattended load, validate the actual render-owned deck under
      // the existing cold edit lease. A stale GUI snapshot is not permission
      // to replace an audible deck, even just after a queued Play.
      if (ghostLoad && (!ghostEnabled_ || ghostLoadDeck_!=id ||
          ghostLoadGeneration_!=gen || generation_[id].load()!=gen ||
          !ghostFromUnchanged() || audioIo_.hasPendingControls() ||
          !ghostTransportSafe(RealtimeControlPlane::capture(engine_),ghostFrom_))) {
        audioIo_.endDeckChange();
        ghostTrackLoaded(id,gen,false);
        return;
      }
      // The render fallback is never a detected BPM or a verified beat grid.
      engine_.loadDeckBuffer(id,{}, {},hasKnownTempo(analysis)?analysis.bpm:120);
      engine_.deck(id).stream=src.get();
      auto old=std::exchange(sources_[id],src);
      audioIo_.endDeckChange();
      auto& meta=deckMeta_[id];
      meta.path=catalogPath;
      meta.name=src->tags.value("title").toString().trimmed();
      if (meta.name.isEmpty()) meta.name=displayName;
      if (meta.name.isEmpty()) meta.name=QFileInfo(path).fileName();
      meta.smart=analysis;
      meta.tempoRefinementPending=false;
      meta.tempoRefinementDone=false;
      meta.tempoRefinementCursor=0;
      meta.tempoGeneration=gen;
      meta.key=QString::fromStdString(analysis.key);
      meta.cues.fill(-1);
      if (old) pool_.start([old]{});
      src->start();
      auto entry=src->tags;
      entry["name"]=meta.name;
      entry["path"]=catalogPath;
      entry["duration"]=src->frames()/48000.0;
      if (safImport) {
        entry["sourceUri"]=requestedSource;
        entry["sourceDisplayName"]=displayName;
        entry["sourceIdentity"]=sourceIdentity;
        entry["sourceKind"]=discovered ? QStringLiteral("mediastore") : QStringLiteral("imported");
        if (discovered) entry["indexSignature"]=sourceInfo.value("indexSignature");
        else if (catalogPath!=path) entry["localCopy"]=path;
      }
      entry["bpm"]=hasKnownTempo(analysis)?analysis.bpm:0.;
      entry["energy"]=analysis.energy;
      entry["key"]=meta.key;
      entry["camelot"]=QString::fromStdString(analysis.camelot);
      entry["exists"]=true;
      entry["favorite"]=false;
      entry["status"]=hasKnownTempo(analysis) ?
        (analysis.manualOverride ? "Manual grid" : "Estimated tempo") : "Tempo unknown";
      for (int i=0;i<library_.size();++i) {
        auto prior=library_[i].toMap();
        if (prior["path"]!=catalogPath) continue;
        entry["favorite"]=prior["favorite"];
        if (src->tags.value("title").toString().trimmed().isEmpty() &&
            !prior.value("sourceDisplayName").toString().isEmpty()) {
          meta.name=prior.value("sourceDisplayName").toString();
          entry["name"]=meta.name;
        }
        for (auto field:{"cues","loopStart","loopEnd","loopEnabled","rating","lastPlayed","plays","playlist"})
          if (prior.contains(field)) entry[field]=prior[field];
        for (auto field:{"indexSignature","sourceUri","sourceDisplayName","sourceIdentity","sourceKind","localCopy"})
          if (!entry.contains(field) && prior.contains(field)) entry[field]=prior[field];
        double start=entry.value("loopStart").toDouble(), end=entry.value("loopEnd").toDouble();
        if (entry.value("loopEnabled").toBool() && start>=0 && end>start && end<=src->frames())
          submitControl({AudioControlOp::LoopSet,id,start,end,0,0,true});
        auto cues=prior["cues"].toList();
        for (int k=0;k<std::min<int>(8,cues.size());++k) meta.cues[k]=cues[k].toDouble();
        library_.removeAt(i);
        break;
      }
      library_.prepend(entry);
      saveEntry(entry);
      meta.waveSummary.clear();
      meta.waveFrameCount=0;
      meta.smallWave.clear();
      meta.profile.clear();
      meta.cover.clear();
      ++meta.mediaRevision;
      maybeScheduleTempoRefinement(id);
      meta.overviewPending=false;
      meta.overviewDone=false;
      meta.overviewGeneration=gen;
      maybeScheduleOverview(id);
      emit catalogChanged();
      if (mixLoading_==id) mixLoading_=-1;
      ghostTrackLoaded(id,gen,true);
      recoveryLoaded(id,gen,true);
      emit loaded(id);
      emit changed();
    },Qt::QueuedConnection);
  });
  return true;
}

void StudioBackend::maybeScheduleOverview(int id) {
  if (id<0 || id>=4 || pauseIndex_) return;
  auto& meta=deckMeta_[id];
  const auto src=sources_[id];
  const unsigned gen=generation_[id].load();
  if(!src || meta.overviewGeneration!=gen || meta.path.isEmpty() ||
     meta.overviewPending || meta.overviewDone)return;
  const auto path=src->path;
  const auto catalogPath=meta.path;
  meta.overviewPending=true;
  indexer_.start([this,path,catalogPath,src,id,gen,frames=src->frames()] {
    if (gen != generation_[id].load()) return;
    auto wave=Overview::compute(path,frames,pauseIndex_);
    if (gen != generation_[id].load()) return;
    // The waveform retains the declared time coordinate; exclude any
    // clean-EOF padding tail from section/silence inference.
    if(wave.coveredFrames && frames) {
      const auto coveredBins=qsizetype((uint64_t(wave.coveredFrames)*size_t(wave.detail.size())+frames-1)/frames);
      wave.profile=trackProfile(wave.detail.left(coveredBins),wave.coveredFrames/48000.);
      wave.profile["coveredFrames"]=qulonglong(wave.coveredFrames);
    }
    QMetaObject::invokeMethod(this,[this,catalogPath,id,gen,wave,frames] {
      if (generation_[id]!=gen) return;
      auto& meta=deckMeta_[id];
      if(meta.overviewGeneration!=gen || meta.path!=catalogPath)return;
      meta.overviewPending=false;
      if(wave.cancelled)return; // guard resume will reschedule exactly once
      meta.overviewDone=true; // terminal failure stays provisional, no retry loop
      meta.waveSummary=wave.detail;
      meta.waveFrameCount=wave.detail.isEmpty()?0:frames;
      meta.smallWave=wave.small;
      meta.cover=wave.cover;
      meta.profile=wave.profile;
      ++meta.mediaRevision;
      emit analysisReady(id);
      if (!wave.cover.isEmpty()) {
        for (auto& row:library_) {
          auto map=row.toMap();
          if (map["path"]!=catalogPath) continue;
          map["cover"]=wave.cover;
          row=map;
          saveEntry(map);
          emit catalogChanged();
          break;
        }
      }
      emit changed();
    },Qt::QueuedConnection);
  });
}

void StudioBackend::maybeScheduleTempoRefinement(int id) {
  if (id<0 || id>=4 || pauseIndex_) return;
  auto& meta=deckMeta_[id];
  const auto source=sources_[id]; // retains any temporary local document snapshot
  const unsigned gen=generation_[id].load();
  if (!source || meta.tempoGeneration!=gen || meta.path.isEmpty() || meta.smart.manualOverride ||
      hasKnownTempo(meta.smart) || meta.tempoRefinementPending || meta.tempoRefinementDone) return;
  const auto frames=source->frames();
  if (frames<=Media::chunk) { meta.tempoRefinementDone=true;return; }
  const auto path=meta.path; // stable catalog identity, not decoder snapshot path
  const auto opening=meta.smart;
  const unsigned cursor=meta.tempoRefinementCursor;
  meta.tempoRefinementPending=true;
  // Bounded separate decoder windows on the existing single low-priority
  // index worker. The playing source's requested slot is never changed.
  indexer_.start([this,id,gen,path,opening,frames,source,cursor] {
    if (generation_[id].load()!=gen) return;
    SmartAnalysisResult result;
    bool valid=smart_.loadCached(opening.trackId,opening.signature,result,true) && hasKnownTempo(result);
    bool interrupted=false;
    unsigned next=cursor;
    if (!valid) {
      std::vector<TempoEstimate> estimates;
      const size_t window=std::min<size_t>(12*48000,frames);
      const size_t latest=frames-window;
      const std::array<size_t,3> starts{std::min(Media::chunk,latest),latest/2,latest-latest/4};
      for (unsigned idx=cursor;idx<starts.size();++idx) {
        const auto start=starts[idx];
        if (generation_[id].load()!=gen) return;
        if (pauseIndex_) { interrupted=true;break; }
        if (std::find(starts.begin(),starts.begin()+idx,start)!=starts.begin()+idx) {
          next=idx+1;continue;
        }
        std::vector<float> l,r;
        if (!Media::readTempoWindow(source->path,start,window,l,r,pauseIndex_)) {
          if (pauseIndex_) { interrupted=true;break; }
          next=idx+1;continue;
        }
        next=idx+1;
        const auto estimate=SmartEngine::estimateTempo(l,r,48000.,double(start)/48000.);
        if (estimate.bpm>0. && estimate.confidence>=0.55) estimates.push_back(estimate);
      }
      if (generation_[id].load()!=gen) return;
      if (!estimates.empty()) {
        // Prefer credible agreement across windows.
        auto score=[&](const TempoEstimate& a) {
          double sum=a.confidence;
          for (const auto& b:estimates) if (&a!=&b &&
              std::abs(a.bpm-b.bpm)<=std::max(1.5,a.bpm*0.015)) sum+=0.7*b.confidence;
          return sum;
        };
        auto best=*std::max_element(estimates.begin(),estimates.end(),
          [&](const auto& a,const auto& b){return score(a)<score(b);});
        const auto [lo,hi]=std::minmax_element(estimates.begin(),estimates.end(),
          [](const auto& a,const auto& b){return a.bpm<b.bpm;});
        best.varianceBpm=hi->bpm-lo->bpm;
        valid=smart_.refineCachedTempo(opening,best,result);
        if (!valid) valid=smart_.loadCached(opening.trackId,opening.signature,result,true) && hasKnownTempo(result);
      }
    }
    QMetaObject::invokeMethod(this,[this,id,gen,path,result,valid,interrupted,next] {
      if (generation_[id].load()!=gen || deckMeta_[id].path!=path) return;
      auto& current=deckMeta_[id];
      current.tempoRefinementPending=false;
      current.tempoRefinementDone=!interrupted;
      current.tempoRefinementCursor=next;
      if (current.smart.manualOverride || hasKnownTempo(current.smart)) return;
      if (valid && hasKnownTempo(result)) {
        if (!submitControl({AudioControlOp::Bpm,id,result.bpm})) {
          current.tempoRefinementDone=false;
          current.tempoRefinementCursor=0; // allow rediscovery after a rejected control
          return;
        }
        current.smart=result;
        ++current.mediaRevision;
        current.tempoRefinementDone=true;
        for (auto& row:library_) {
          auto entry=row.toMap();
          if (entry["path"]!=path) continue;
          entry["bpm"]=result.bpm;
          entry["status"]=result.manualOverride ? "Manual grid" : "Estimated tempo";
          row=entry;saveEntry(entry);
          emit catalogChanged();break;
        }
        emit analysisReady(id);
      }
      emit changed();
    },Qt::QueuedConnection);
  },1); // tempo metadata needed for Sync outranks optional overview/index
}

bool StudioBackend::load(int deckIdx, const QUrl& url) {
  return openTrackInternal(deckIdx, url.isLocalFile() ? url.toLocalFile() : url.toString(QUrl::FullyEncoded), true);
}

bool StudioBackend::loadDemoTracks() {
  ghostManualActivity();
  releaseTransportCues();
  const double sr = 48000.0;
  const double bpm = 124.0;
  const double beat = 60.0 / bpm;
  const std::size_t len = static_cast<std::size_t>(16.0 * beat * sr); // 4 bars loopable

  for (int d = 0; d < 2; ++d) {
    std::vector<float> L(len), R(len);
    for (std::size_t i = 0; i < len; ++i) {
      const double t = static_cast<double>(i) / sr;
      const double bf = std::fmod(t / beat, 1.0);
      const float kick = static_cast<float>(std::sin(kTwoPi * (54.0 + 120.0 * std::exp(-bf * 35.0)) * bf * beat) * std::exp(-bf * 14.0) * 0.7);
      const float tone = static_cast<float>(std::sin(kTwoPi * (d == 0 ? 220.0 : 329.63) * t) * 0.22);
      L[i] = std::clamp(kick + tone, -0.95f, 0.95f);
      R[i] = L[i];
    }
    const QString nm = d == 0 ? QStringLiteral("DjFila_Native_Groove_A.wav") : QStringLiteral("DjFila_Native_Synth_B.wav");
    const auto analysis = smart_.analyzeSync(L, R, sr, nm.toStdString(), nm.toStdString());
    releaseMidiVciDeck(d);
    ++generation_[d];
    deckMeta_[d].path.clear();
    deckMeta_[d].cover.clear();
    deckMeta_[d].smallWave.clear();
    deckMeta_[d].profile.clear();
    audioIo_.beginDeckChange();
    engine_.loadDeckBuffer(static_cast<std::size_t>(d), L, R, 124.0f);
    audioIo_.endDeckChange();
    if (auto old=std::exchange(sources_[d],{})) pool_.start([old]{});
    submitControl({AudioControlOp::LoopSet,d,0.,double(len-16),0,0,true});
    deckMeta_[d].name = nm;
    deckMeta_[d].key = QString::fromStdString(analysis.key.empty() ? "Am" : analysis.key);
    deckMeta_[d].smart = analysis;
    // The built-in demo signal has an explicitly generated tempo.
    deckMeta_[d].smart.bpm=124.;
    deckMeta_[d].smart.bpmConfidence=1.;
    deckMeta_[d].tempoRefinementPending=false;
    deckMeta_[d].tempoRefinementDone=true;
    deckMeta_[d].tempoGeneration=generation_[d].load();
    rebuildWaveSummary(d);
    emit loaded(d);
  }
  emit changed();
  return true;
}

QStringList StudioBackend::devices() const {
  QStringList out;
  for (const auto& d : outputList_) out.append(d.description());
  if (out.isEmpty()) out.append(QStringLiteral("Offscreen / No Audio Output"));
  return out;
}

QStringList StudioBackend::inputDevices() const {
  QStringList out;
  for (const auto& d : inputList_) out.append(d.description());
  return out;
}

namespace {
QAudioFormat chooseDeviceFormat(const QAudioDevice& device, int channels) {
  if (channels != 1 && channels != 2 && channels != 4 && channels != 6 && channels != 8) return {};
  const auto preferred=device.preferredFormat();
  QAudioFormat format;
  format.setChannelCount(channels);
#ifdef Q_OS_ANDROID
  // Use Android's advertised native rate/PCM where possible; avoid forcing
  // floating-point OpenSL ES conversion or mismatched hardware sample clocks.
  if (preferred.channelCount()==channels && device.isFormatSupported(preferred))
    return preferred;
  format.setSampleRate(preferred.sampleRate()>0 ? preferred.sampleRate() : AudioOutputAdapter::kEngineRate);
  format.setSampleFormat(QAudioFormat::Int16);
  if (device.isFormatSupported(format)) return format;
#endif
#ifdef Q_OS_WIN
  // The native sink cannot preserve a multi-bus route on a different
  // endpoint channel layout. Reject it before stopping the working sink.
  if(channels>2 && preferred.channelCount()!=channels) return {};
  // Prefer the selected endpoint's actual shared-mode format. The fixed-rate
  // PHANTOM render adapter handles conversion; avoid a second resampler.
  if (preferred.channelCount()==channels && device.isFormatSupported(preferred))
    return preferred;
#endif
  format.setSampleRate(AudioOutputAdapter::kEngineRate);
  format.setSampleFormat(QAudioFormat::Float);
  if (device.isFormatSupported(format)) return format;

  // Prefer the OS/device's reported native format if it matches the requested
  // layout. Otherwise negotiate supported alternatives without changing DSP rate.
  if (preferred.channelCount()==channels && device.isFormatSupported(preferred)) return preferred;
  const int rates[]={preferred.sampleRate(),48000,44100,96000,88200,32000,24000,16000,22050,192000,8000};
  const QAudioFormat::SampleFormat samples[]={preferred.sampleFormat(),QAudioFormat::Float,
      QAudioFormat::Int16,QAudioFormat::Int32,QAudioFormat::UInt8};
  for (int rate:rates) {
    if (rate<8000 || rate>384000) continue;
    format.setSampleRate(rate);
    for (auto sample:samples) {
      if (sample==QAudioFormat::Unknown) continue;
      format.setSampleFormat(sample);
      if (device.isFormatSupported(format)) return format;
    }
  }
  return {};
}
DevicePcm devicePcm(QAudioFormat::SampleFormat sample) {
  switch (sample) {
    case QAudioFormat::UInt8: return DevicePcm::UInt8;
    case QAudioFormat::Int16: return DevicePcm::Int16;
    case QAudioFormat::Int32: return DevicePcm::Int32;
    default: return DevicePcm::Float32;
  }
}
}

QVariantList StudioBackend::channelOptions(int index) const {
  QVariantList result;
  if (index<0 || index>=outputList_.size()) return result;
  for (int count:{2,4,6,8,1}) {
    if (chooseDeviceFormat(outputList_[index],count).isValid()) result.append(count);
  }
  return result;
}

void StudioBackend::configure(int deviceIndex,int bufferSize) {
  if (deviceIndex<0) deviceIndex=defaultOutputIndex();
  const auto options=channelOptions(deviceIndex);
  if (!options.isEmpty()) {
    const int channels=audioSink_ && deviceIndex==activeOutputIdx_ && options.contains(audioIo_.channels())
        ? audioIo_.channels() : options.first().toInt();
    configureOutputs(deviceIndex,bufferSize,channels);
  } else {
    if (!audioSink_) outputError_=QStringLiteral("No compatible audio output device.");
    emit changed();
    emit problem(QStringLiteral("No compatible audio output. Check the device in Diagnostics."));
  }
}

bool StudioBackend::configureOutputs(int index,int frames,int channels) {
  if (audioSource_ || recorder_.active()) {
    emit problem("Disconnect the microphone and stop recording before changing output.");
    return false;
  }
  if (index<0 || index>=outputList_.size()) {
    emit problem("Select an available audio output.");
    return false;
  }
  const QAudioDevice device=outputList_[index];
  const QAudioFormat fmt=chooseDeviceFormat(device,channels);
  if (!fmt.isValid()) {
    emit problem("No supported format for the selected channel layout.");
    return false;
  }
  // On Android request focus before destroying the existing output. Failure
  // must not make the UI claim playback is ready or silently switch endpoint.
  if (!PlatformAudioSession::requestAudioFocus()) {
    const auto detail=PlatformAudioSession::lastAudioFocusError();
    const auto reason=detail.isEmpty() ? QStringLiteral("Android audio focus denied.") : detail;
    if (!audioSink_) outputError_=reason;
    emit changed();
    emit problem(reason + QStringLiteral(" Return to PHANTOM and press Play to retry."));
    return false;
  }
  releaseTransportCues();
  std::array<int,4> buses{};
  std::array<float,4> levels{};
  const bool sameRoute=audioSink_ && outputId_==device.id() && audioIo_.channels()==channels;
  if (sameRoute) for (int i=0;i<4;++i) {
    buses[i]=audioIo_.routeBus(i);
    levels[i]=audioIo_.routeLevel(i);
  }

  // A new endpoint gets a master-only route. Never carry a cue/booth route or
  // a private preview to an output with a different physical channel layout.
  if (!sameRoute) {
    stopTransitionPreview();
    stopAllSamples();
    if (splitCue_) setSplitCue(false);
  }
  if (audioSink_) {
    QObject::disconnect(audioSink_.get(),nullptr,this,nullptr);
    audioSink_->stop();
#ifdef Q_OS_WIN
    sinkUnderruns_+=audioSink_->underruns();
#endif
    audioSink_.reset();
  }
  audioIo_.stopStream();
  activeOutputIdx_=index;
  outputId_=device.id();
  activeBufferSize_=std::clamp(frames,128,2048);
  outputError_.clear();
  // DSP is prepared once at 48 kHz with bounded block capacity. Reopening a
  // sink must not reset EQ, effects, samples, deck phase or pending controls.
  phantomStartupTrace("backend: constructing audio sink");
  audioSink_=std::make_unique<StudioAudioSink>(device,fmt);
  phantomStartupTrace("backend: audio sink constructed");
#ifdef Q_OS_WIN
  const auto deviceFrames=windowsOutputTransportFrames(activeBufferSize_,fmt.sampleRate());
  const bool fullTransport=true;
#else
  const bool mobile=PlatformAudioSession::isAndroidPlatform();
  const auto deviceFrames=outputTransportFrames(activeBufferSize_,fmt.sampleRate(),mobile);
  const bool fullTransport=mobile;
#endif
  audioSink_->setBufferSize(deviceFrames*fmt.bytesPerFrame());
  audioIo_.startStream(activeBufferSize_,channels,fmt.sampleRate(),devicePcm(fmt.sampleFormat()),
                       fullTransport ? deviceFrames : 0);
  audioIo_.setSplitCueOutput(splitCue_);
  if (sameRoute) for (int i=0;i<(channels+1)/2;++i) audioIo_.setPair(i,buses[i],levels[i]);

  const QPointer<StudioAudioSink> sink(audioSink_.get());
  connect(audioSink_.get(), &StudioAudioSink::stateChanged, this, [this,sink](QtAudio::State state) {
    if (!sink || sink.data()!=audioSink_.get()) return;
    if (state==QtAudio::StoppedState) {
      const auto error=sink->error();
      QString detail;
#ifdef Q_OS_WIN
      detail=sink->nativeErrorText();
#endif
      stopOutput(QStringLiteral("Audio output stopped (error %1 %2). Select an output to resume.").arg(int(error)).arg(detail));
    } else {
      // Qt Android reports a physical queue underrun after emitting Idle.
      // This connection is queued, so its current error is already set.
      if (state==QtAudio::IdleState && sink->state()==QtAudio::IdleState &&
          sink->error()==QtAudio::UnderrunError) ++sinkUnderruns_;
      // Idle/active/suspended status is read from the actual sink, not deck play flags.
      emit changed();
    }
  },Qt::QueuedConnection);
  refreshAudioDevices();
  if (!audioSink_) return false;
  audioIo_.setRealtimeActive(true);
  phantomStartupTrace("backend: starting audio sink");
#if defined(Q_OS_ANDROID) || defined(Q_OS_WIN)
  audioSink_->start([this](char* data,qint64 bytes) {
    return audioIo_.pullTransport(data,bytes);
  },qint64(deviceFrames)*fmt.bytesPerFrame());
#else
  audioSink_->start(&audioIo_);
#endif
  phantomStartupTrace("backend: audio sink start returned");
  if (audioSink_->error()!=QtAudio::NoError || audioSink_->state()==QtAudio::StoppedState) {
    const auto error=audioSink_->error();
    QString detail;
#ifdef Q_OS_WIN
    detail=audioSink_->nativeErrorText();
#endif
    stopOutput(QStringLiteral("Could not start the selected output (error %1 %2).").arg(int(error)).arg(detail));
    return false;
  }
  platformAudioInterrupted_=false;
  emit changed();
  return true;
}

bool StudioBackend::mapOutput(int pair,int bus,double level,bool confirmed) {
  if (!audioSink_ || (micSourceIo_ && bus && level>0 && !confirmed)) return false;
  const auto snapshot=audioIo_.engineSnapshot();
  if (previewDeck_>=0 || audioIo_.hasPendingControls() ||
      std::any_of(snapshot.decks.begin(),snapshot.decks.end(),[](const auto& d){return d.cuePreviewOnly;})) {
    emit problem(QStringLiteral("Stop private preview and let audio controls settle before changing output routing."));
    return false;
  }
  const bool ok=audioIo_.setPair(pair,bus,float(level));
  if (ok) emit changed();
  return ok;
}

QString StudioBackend::info() const {
  const auto d = audioIo_.engineSnapshot().diagnostics;
  return QStringLiteral("%1 Hz · %2f · %3% DSP · %4 LUFS")
      .arg(static_cast<int>(d.sampleRate))
      .arg(d.bufferSize)
      .arg(d.dspLoadPercent, 0, 'f', 1)
      .arg(d.masterLufs, 0, 'f', 1);
}

void StudioBackend::updates(bool) {
  emit problem(QStringLiteral("PHANTOM operates 100% offline. No automatic online updates are performed."));
}

void StudioBackend::record() {
  if (recorder_.status().active) {
    stopMultitrackRecording();
  } else {
    startMultitrackRecording({},false);
  }
  emit changed();
}

void StudioBackend::setKeepAwake(bool on) {
  setScreenValue(QStringLiteral("awake"), on);
  PlatformAudioSession::setKeepScreenOn(on);
}

void StudioBackend::setPlatformPickerActive(bool active) {
  if (PlatformAudioSession::isAndroidPlatform()) platformPickerActive_=active;
}

QVariantMap StudioBackend::androidInsets() const {
  return PlatformAudioSession::windowInsets();
}

void StudioBackend::interruptPlatformAudio(const QString& reason) {
  if (!PlatformAudioSession::isAndroidPlatform() || !audioSink_) return;
  platformAudioInterrupted_=true;
  interruptedChannels_=audioIo_.channels()>0 ? audioIo_.channels() : 2;
  interruptedOutputId_=outputId_;
  // Shared stopOutput() drops the stale sink buffer, pauses local decks,
  // closes live input/recording and abandons audio focus. Never auto-resume.
  stopOutput(reason);
}

void StudioBackend::beginBackgroundDeckPlayback() {
#ifdef Q_OS_ANDROID
  if (platformBackground_ || backgroundPlaybackRequested_ ||
      QGuiApplication::applicationState()!=Qt::ApplicationActive) return;
  backgroundIdleTicks_=0;
  backgroundPlaybackRequested_=PlatformAudioSession::beginBackgroundPlayback();
  if (!backgroundPlaybackRequested_)
    emit problem(QStringLiteral("Playback works while visible, but Android background playback permission is unavailable."));
#endif
}

bool StudioBackend::ensurePlatformAudioForPlayback() {
  if (!PlatformAudioSession::isAndroidPlatform()) {
    // The offscreen regression entry point examines DSP without an OS endpoint.
    // A visible workstation must never enter PLAY while no sink is available.
    if (QGuiApplication::platformName() == QLatin1String("offscreen") || outputActive()) return true;
    emit problem(QStringLiteral("No active audio output. Select a device in Diagnostics."));
    return false;
  }
  if (platformBackground_ && !PlatformAudioSession::backgroundPlaybackActive()) return false;
  if (outputActive()) {
    // An explicit output setup may have happened after the interruption.
    platformAudioInterrupted_=false;
    return true;
  }
  // A cold Android launch intentionally has no sink/focus. Every explicit
  // foreground Play can negotiate it, including a retry after focus denial.
  refreshAudioDevices();
  if (outputList_.isEmpty()) {
    outputError_=QStringLiteral("No Android media audio output available.");
    emit changed();
    emit problem(outputError_);
    return false;
  }
  int index=defaultOutputIndex();
  int channels=2;
  if (platformAudioInterrupted_) {
    const auto it=std::find_if(outputList_.begin(), outputList_.end(),
        [this](const auto& device){return device.id()==interruptedOutputId_;});
    if (it==outputList_.end()) {
      // Keep the previous explicit route after a headphone/USB disconnect.
      // Never move a private cue/master to a loudspeaker automatically.
      emit problem(QStringLiteral("Previous output disconnected. Select an audio output in Diagnostics."));
      return false;
    }
    index=static_cast<int>(it-outputList_.begin());
    channels=interruptedChannels_;
  }
  const auto options=channelOptions(index);
  if (options.isEmpty()) {
    outputError_=QStringLiteral("No suitable Android media output. Select a device in Diagnostics.");
    emit changed();
    emit problem(outputError_);
    return false;
  }
  if (!options.contains(channels)) {
    if (platformAudioInterrupted_) {
      emit problem(QStringLiteral("Previous channel layout unavailable. Select an audio output in Diagnostics."));
      return false;
    }
    channels=options.first().toInt();
  }
  if (!configureOutputs(index, activeBufferSize_, channels)) return false;
  platformAudioInterrupted_=false;
  return true;
}

bool StudioBackend::submitControl(const AudioControlCommand& cmd) {
  const auto before=audioIo_.rejectedControls();
  if (audioIo_.submitControl(cmd)) return true;
  if(audioIo_.rejectedControls()==before) {emit problem(QStringLiteral("Invalid audio control value."));return false;}
  previewDeck_=-1;splitCue_=false;pendingControlRecovery_=audioIo_.rejectedControls();
  setEmergencyMicMute(true);
  if(automix_) endAutomix(QStringLiteral("Audio controls overloaded"));
  emit problem(QStringLiteral("Audio control queue overloaded. Transport stopped safely and mic muted; press Play when ready."));
  return false;
}

bool StudioBackend::submitManualControl(const AudioControlCommand& cmd) {
  if((automix_ || ghostEnabled_) && cmd.deck>=0 && cmd.deck<4) {
    const auto d=deckSnapshot(cmd.deck);
    if(RealtimeControlPlane::takesOverTransition(cmd,d.playing,d.scratching,d.frames())) {
      ghostManualActivity();
      if (automix_) endAutomix("Manual takeover");
    }
  }
  return submitControl(cmd);
}

quint32 StudioBackend::transportCue(int deckIdx,bool pressed,quint32 gesture) {
  if (deckIdx<0 || deckIdx>=4) return 0;
  // CueUp always has priority over locks/recovery/role changes. A stale QML
  // release cannot operate a newly installed track (render epoch guard).
  if (!pressed) {
    if (!gesture || cuePressToken_[deckIdx]!=gesture) return 0;
    cuePressToken_[deckIdx]=0;
    const bool ok=submitControl({AudioControlOp::CueUp,deckIdx,double(cuePressEpoch_[deckIdx])});
    emit changed();
    return ok ? gesture : 0;
  }
  if (cuePressToken_[deckIdx]) return 0; // another local press owns this gesture
  if (controlsLocked_ || platformBackground_ || concertMode_ || recoveryRestoring_ ||
      linkClientRequested_ || link_.status().value("role")==QLatin1String("client") ||
      previewDeck_>=0) return 0;
  const auto d=deckSnapshot(deckIdx);
  if (!d.frames() || d.scratching || d.cuePreviewOnly) return 0;
  // Marker-only placement and return do not need a new audio endpoint. Only
  // a paused deck at its marker may start a momentary audible transport.
  bool audition=false;
  if (!d.playing && std::abs(d.playhead-d.transportCueFrame)<=1.0) {
    if (d.reverse || d.loopEnabled || d.decodeStatus==PlaybackAvailability::Failed) {
      emit problem(QStringLiteral("Exit reverse/loop or resolve decode failure before CUE audition."));
    } else audition=ensurePlatformAudioForPlayback();
  }
  cuePressEpoch_[deckIdx]=d.transportCueEpoch;
  if (!submitManualControl({AudioControlOp::CueDown,deckIdx,double(d.transportCueEpoch),0,0,0,audition}))
    return 0;
  // Local UI releases identify the exact press. A stale cancel/release
  // from an earlier view cannot cancel a newer gesture on the same deck.
  if (++nextCuePressToken_==0) ++nextCuePressToken_;
  cuePressToken_[deckIdx]=nextCuePressToken_;
  emit changed();
  return cuePressToken_[deckIdx];
}

void StudioBackend::releaseTransportCues() {
  for (int id=0;id<4;++id) if (cuePressToken_[id]) transportCue(id,false,cuePressToken_[id]);
}

void StudioBackend::action(int deckIdx, int op) {
  if (recoveryRestoring_) cancelRecoveryRestore();
  if (deckIdx < 0 || deckIdx >= 4) return;
  const auto linkStatus = link_.status();
  if (linkClientRequested_ || linkStatus.value("role") == QLatin1String("client")) {
    if (linkStatus.value("role") != QLatin1String("client") ||
        linkStatus.value("state").toInt() != static_cast<int>(LinkConnectionState::Connected) ||
        !(linkStatus.value("deckMask").toInt() & (1 << deckIdx))) return;
    if (op == -2) link_.sendCommand({{"id", deckIdx}, {"op", "play"}, {"value", 0}});
    else if (op == 1) {
      const auto decks = link_.remoteSessionState().value("decks").toList();
      const bool curPlay = (deckIdx < decks.size()) ? decks[deckIdx].toMap().value("playing").toBool() : false;
      link_.sendCommand({{"id", deckIdx}, {"op", "play"}, {"value", curPlay ? 0 : 1}});
    } else if (op == 0) {
      link_.sendCommand({{"id", deckIdx}, {"op", "play"}, {"value", 0}});
      link_.sendCommand({{"id", deckIdx}, {"op", "seek"}, {"value", 0.0}});
    }
    return;
  }
  const auto d=deckSnapshot(deckIdx);
  if (op == -2) submitManualControl({AudioControlOp::Play,deckIdx,0,0,0,0,false});
  else if (op == 1) {
    if (!d.playing && d.frames()==0) {
      emit problem(QStringLiteral("Load a track on Deck %1 first.").arg(QChar('A'+deckIdx)));
      emit changed(); return;
    }
    if (!d.playing && !ensurePlatformAudioForPlayback()) return;
    if (previewDeck_==deckIdx) stopTransitionPreview();
    if (submitManualControl({AudioControlOp::TogglePlay,deckIdx}) && !d.playing && d.stream) {
      beginBackgroundDeckPlayback();
      updateTrack(deckMeta_[deckIdx].path,"play",true);
    }
  } else if (op==0) submitManualControl({AudioControlOp::StopReset,deckIdx});
  emit changed();
}

double StudioBackend::value(int channelKey) const {
  if (channelKey < 0 || channelKey >= static_cast<int>(mixerValues_.size())) return 0.0;
  return mixerValues_[static_cast<std::size_t>(channelKey)];
}

QString StudioBackend::deckTempoState(int deckIdx,std::size_t frames) const {
  if(!frames)return QStringLiteral("empty");
  const auto& meta=deckMeta_[deckIdx];
  if(hasKnownTempo(meta.smart))return QStringLiteral("known");
  if(meta.tempoRefinementPending)return QStringLiteral("pending");
  if(sources_[deckIdx] && frames>Media::chunk && !meta.tempoRefinementDone &&
      !meta.smart.manualOverride && meta.tempoGeneration==generation_[deckIdx].load())
    return QStringLiteral("queued");
  return QStringLiteral("unknown");
}

QVariantMap StudioBackend::state(int deckIdx) const {
  QVariantMap m;
  if (deckIdx < 0 || deckIdx >= 4) return m;
  const auto d=deckSnapshot(deckIdx);
  const auto& meta = deckMeta_[deckIdx];
  m[QStringLiteral("name")] = meta.name;
  m[QStringLiteral("key")] = meta.key;
  m[QStringLiteral("wave")] = meta.waveSummary.isEmpty() && d.stream && sources_[deckIdx] ? sources_[deckIdx]->waveform() : meta.waveSummary;
  m["smallWave"]=meta.smallWave;
  m["waveFrameCount"]=qulonglong(meta.waveSummary.isEmpty() && sources_[deckIdx]
      ? sources_[deckIdx]->waveFrameCount() : (meta.waveFrameCount?meta.waveFrameCount:d.frames()));
  m["cover"]=meta.cover;
  m[QStringLiteral("count")] = static_cast<qint64>(d.frames());
  m[QStringLiteral("frame")] = static_cast<qint64>(d.playhead);
  m[QStringLiteral("rate")] = 48000;
  m[QStringLiteral("speed")] = static_cast<double>(d.effectiveRate);
  m[QStringLiteral("baseSpeed")] = static_cast<double>(d.rate);
  m[QStringLiteral("halfSpeedBusy")] = d.halfSpeedBusy();
  const bool knownBpm=d.frames()>0 && hasKnownTempo(meta.smart);
  m[QStringLiteral("bpm")] = knownBpm ? meta.smart.bpm : 0.;
  m[QStringLiteral("beatFrame")] = knownBpm ? static_cast<qint64>(meta.smart.beatOffsetSec * 48000.0) : qint64(0);
  m["bpmPending"]=meta.tempoRefinementPending;
  m["bpmKnown"]=knownBpm;
  m["bpmState"]=deckTempoState(deckIdx,d.frames());
  const bool isReady = d.frames() > 0;
  const auto syncInfo = deckSyncState(deckIdx);
  m[QStringLiteral("ready")] = isReady;
  m[QStringLiteral("playing")] = isReady && d.playing;
  m[QStringLiteral("decodeStatus")]=int(d.decodeStatus);
  m[QStringLiteral("buffering")]=d.decodeStatus==PlaybackAvailability::Buffering;
  m[QStringLiteral("decodeFailed")]=d.decodeStatus==PlaybackAvailability::Failed;
  m[QStringLiteral("cuePreview")] = d.cuePreviewOnly;
  m[QStringLiteral("transportCueFrame")] = static_cast<qint64>(d.transportCueFrame);
  m[QStringLiteral("transportCueHeld")] = d.transportCueHeld;
  m[QStringLiteral("syncState")] = syncInfo.value("state");
  m[QStringLiteral("syncLabel")] = syncInfo.value("label");
  m[QStringLiteral("gridConfirmed")] = knownBpm && meta.smart.manualOverride;
  m[QStringLiteral("bpmConfidence")] = knownBpm ? meta.smart.bpmConfidence : 0.;
  m[QStringLiteral("camelot")] = QString::fromStdString(meta.smart.camelot);
  m[QStringLiteral("energy")] = meta.smart.energy;
  m[QStringLiteral("reverse")] = d.reverse;
  m[QStringLiteral("slipMode")] = d.slipMode;
  m[QStringLiteral("scratching")] = d.scratching;
  m[QStringLiteral("loop")] = d.loopEnabled;
  m[QStringLiteral("start")] = static_cast<qint64>(d.loopStart);
  m[QStringLiteral("end")] = static_cast<qint64>(d.loopEnd);
  m[QStringLiteral("keyLock")] = d.keyLock;
  m[QStringLiteral("pfl")] = d.pfl;
  m[QStringLiteral("peak")] = static_cast<double>(d.peakMeter);
  m[QStringLiteral("trim")] = static_cast<double>(d.trim);
  m[QStringLiteral("filter")] = static_cast<double>(d.filterPos);
  m[QStringLiteral("echo")] = static_cast<double>(d.fxSend);
  m[QStringLiteral("splitCue")] = splitCue_;
  m[QStringLiteral("cueMix")] = cueMix_;
  m[QStringLiteral("automix")] = automix_;
  m[QStringLiteral("fxSlot")] = d.fxSlot;
  m[QStringLiteral("fxPendingSlot")] = d.fxPendingSlot;
  m[QStringLiteral("backJumpPending")]=d.backJumpPending;
  m[QStringLiteral("backJumpSerial")]=d.backJumpSerial;
  m[QStringLiteral("backJumpResult")]=d.backJumpResult;
  const auto fxDiagnostics=audioIo_.engineSnapshot().diagnostics;
  const bool fxStart=knownBpm && std::isfinite(d.rate) && d.rate>=.5f && d.rate<=2.f && d.playing && d.decodeStatus==PlaybackAvailability::Ready &&
      !d.cuePreviewOnly && !d.transportCueDown && !d.transportCueHeld &&
      !d.loopEnabled && !d.reverse && !d.slipMode && !d.scratching &&
      !safeMode() && !controlsLocked_ && !platformBackground_ && !concertMode_ &&
      !stageView_ && !recoveryRestoring_ && !automix_ && !linkClientRequested_ &&
      QGuiApplication::applicationState()!=Qt::ApplicationSuspended &&
      QGuiApplication::applicationState()!=Qt::ApplicationHidden &&
      std::abs(meta.smart.bpm-d.bpm)<=.01 && !fxDiagnostics.safeMode;
  m[QStringLiteral("padFxStart")]=fxStart;
  constexpr const char* fxKeys[]={"padFxHalf","padFxWhole","padFxDub","padFxLp","padFxHp"};
  for(int slot=0;slot<5;++slot)m[QString::fromLatin1(fxKeys[slot])]=fxStart && BeatPadEcho::framesFor(slot,meta.smart.bpm,d.rate,fxDiagnostics.sampleRate)>0;
  const auto backDistance=AudioEngine::backJumpFrames(meta.smart.bpm);
  m[QStringLiteral("padFxHalfSpeed")]=fxStart && d.rate>=1.f && !d.keyLock && !d.backJumpPending;
  m[QStringLiteral("padFxBack")]=fxStart && !d.halfSpeedBusy() && !d.backJumpPending && backDistance>0. && d.playhead>=backDistance;

  int cueMask = 0;
  QVariantList cueList;
  for (int i = 0; i < 8; ++i) {
    if (meta.cues[i] >= 0.0) cueMask |= (1 << i);
    cueList.append(meta.cues[i]);
  }
  m[QStringLiteral("cueMask")] = cueMask;
  m[QStringLiteral("cues")] = cueList;
  QVariantList suggested;
  for (const auto& sc : meta.smart.suggestedCues) {
    if (suggested.size() >= 4) break;
    suggested.append(QVariantMap{
      {"label", QString::fromStdString(sc.label)},
      {"frame", static_cast<qint64>(sc.timeSec * 48000.0)},
      {"timeSec", sc.timeSec}
    });
  }
  m[QStringLiteral("suggestedCues")] = suggested;
  return m;
}

QVariantMap StudioBackend::deckTransportState(int deckIdx) const {
  QVariantMap m;
  if (deckIdx < 0 || deckIdx >= 4) return m;
  const auto d = deckSnapshot(deckIdx);
  const auto& meta = deckMeta_[deckIdx];
  const bool knownBpm = d.frames() > 0 && hasKnownTempo(meta.smart);
  const bool isReady = d.frames() > 0;
  const auto syncInfo = deckSyncState(deckIdx);
  m[QStringLiteral("mediaRev")] = meta.mediaRevision;
  m[QStringLiteral("waveProvisional")] = meta.waveSummary.isEmpty() && d.stream && sources_[deckIdx] != nullptr;
  m[QStringLiteral("count")] = static_cast<qint64>(d.frames());
  m[QStringLiteral("frame")] = static_cast<qint64>(d.playhead);
  m[QStringLiteral("rate")] = 48000;
  m[QStringLiteral("speed")] = static_cast<double>(d.effectiveRate);
  m[QStringLiteral("baseSpeed")] = static_cast<double>(d.rate);
  m[QStringLiteral("halfSpeedBusy")] = d.halfSpeedBusy();
  m[QStringLiteral("bpm")] = knownBpm ? meta.smart.bpm : 0.;
  m[QStringLiteral("beatFrame")] = knownBpm ? static_cast<qint64>(meta.smart.beatOffsetSec * 48000.0) : qint64(0);
  m[QStringLiteral("bpmPending")] = meta.tempoRefinementPending;
  m[QStringLiteral("bpmKnown")] = knownBpm;
  m[QStringLiteral("bpmState")] = deckTempoState(deckIdx,d.frames());
  m[QStringLiteral("ready")] = isReady;
  m[QStringLiteral("playing")] = isReady && d.playing;
  m[QStringLiteral("decodeStatus")] = int(d.decodeStatus);
  m[QStringLiteral("buffering")] = d.decodeStatus == PlaybackAvailability::Buffering;
  m[QStringLiteral("decodeFailed")] = d.decodeStatus == PlaybackAvailability::Failed;
  m[QStringLiteral("cuePreview")] = d.cuePreviewOnly;
  m[QStringLiteral("transportCueFrame")] = static_cast<qint64>(d.transportCueFrame);
  m[QStringLiteral("transportCueHeld")] = d.transportCueHeld;
  m[QStringLiteral("syncState")] = syncInfo.value(QStringLiteral("state"));
  m[QStringLiteral("syncLabel")] = syncInfo.value(QStringLiteral("label"));
  m[QStringLiteral("gridConfirmed")] = knownBpm && meta.smart.manualOverride;
  m[QStringLiteral("bpmConfidence")] = knownBpm ? meta.smart.bpmConfidence : 0.;
  m[QStringLiteral("reverse")] = d.reverse;
  m[QStringLiteral("slipMode")] = d.slipMode;
  m[QStringLiteral("scratching")] = d.scratching;
  m[QStringLiteral("loop")] = d.loopEnabled;
  m[QStringLiteral("start")] = static_cast<qint64>(d.loopStart);
  m[QStringLiteral("end")] = static_cast<qint64>(d.loopEnd);
  m[QStringLiteral("keyLock")] = d.keyLock;
  m[QStringLiteral("pfl")] = d.pfl;
  m[QStringLiteral("peak")] = static_cast<double>(d.peakMeter);
  m[QStringLiteral("trim")] = static_cast<double>(d.trim);
  m[QStringLiteral("filter")] = static_cast<double>(d.filterPos);
  m[QStringLiteral("echo")] = static_cast<double>(d.fxSend);
  m[QStringLiteral("splitCue")] = splitCue_;
  m[QStringLiteral("cueMix")] = cueMix_;
  m[QStringLiteral("automix")] = automix_;
  m[QStringLiteral("fxSlot")] = d.fxSlot;
  m[QStringLiteral("fxPendingSlot")] = d.fxPendingSlot;
  m[QStringLiteral("backJumpPending")]=d.backJumpPending;
  m[QStringLiteral("backJumpSerial")]=d.backJumpSerial;
  m[QStringLiteral("backJumpResult")]=d.backJumpResult;
  const auto fxDiagnostics=audioIo_.engineSnapshot().diagnostics;
  const bool fxStart=knownBpm && std::isfinite(d.rate) && d.rate>=.5f && d.rate<=2.f && d.playing && d.decodeStatus==PlaybackAvailability::Ready &&
      !d.cuePreviewOnly && !d.transportCueDown && !d.transportCueHeld &&
      !d.loopEnabled && !d.reverse && !d.slipMode && !d.scratching &&
      !safeMode() && !controlsLocked_ && !platformBackground_ && !concertMode_ &&
      !stageView_ && !recoveryRestoring_ && !automix_ && !linkClientRequested_ &&
      QGuiApplication::applicationState()!=Qt::ApplicationSuspended &&
      QGuiApplication::applicationState()!=Qt::ApplicationHidden &&
      std::abs(meta.smart.bpm-d.bpm)<=.01 && !fxDiagnostics.safeMode;
  m[QStringLiteral("padFxStart")]=fxStart;
  constexpr const char* fxKeys[]={"padFxHalf","padFxWhole","padFxDub","padFxLp","padFxHp"};
  for(int slot=0;slot<5;++slot)m[QString::fromLatin1(fxKeys[slot])]=fxStart && BeatPadEcho::framesFor(slot,meta.smart.bpm,d.rate,fxDiagnostics.sampleRate)>0;
  const auto backDistance=AudioEngine::backJumpFrames(meta.smart.bpm);
  m[QStringLiteral("padFxHalfSpeed")]=fxStart && d.rate>=1.f && !d.keyLock && !d.backJumpPending;
  m[QStringLiteral("padFxBack")]=fxStart && !d.halfSpeedBusy() && !d.backJumpPending && backDistance>0. && d.playhead>=backDistance;

  int cueMask = 0;
  QVariantList cueList;
  cueList.reserve(8);
  for (int i = 0; i < 8; ++i) {
    if (meta.cues[i] >= 0.0) cueMask |= (1 << i);
    cueList.append(meta.cues[i]);
  }
  m[QStringLiteral("cueMask")] = cueMask;
  m[QStringLiteral("cues")] = cueList;
  return m;
}

QVariantMap StudioBackend::deckMediaMeta(int deckIdx) const {
  QVariantMap m;
  if (deckIdx < 0 || deckIdx >= 4) return m;
  const auto d = deckSnapshot(deckIdx);
  const auto& meta = deckMeta_[deckIdx];
  m[QStringLiteral("mediaRev")] = meta.mediaRevision;
  m[QStringLiteral("name")] = meta.name;
  m[QStringLiteral("key")] = meta.key;
  m[QStringLiteral("camelot")] = QString::fromStdString(meta.smart.camelot);
  m[QStringLiteral("energy")] = meta.smart.energy;
  m[QStringLiteral("cover")] = meta.cover;
  m[QStringLiteral("wave")] = meta.waveSummary.isEmpty() && d.stream && sources_[deckIdx]
      ? sources_[deckIdx]->waveform()
      : meta.waveSummary;
  m[QStringLiteral("smallWave")] = meta.smallWave;
  m[QStringLiteral("waveFrameCount")]=qulonglong(meta.waveSummary.isEmpty() && sources_[deckIdx]
      ? sources_[deckIdx]->waveFrameCount() : (meta.waveFrameCount?meta.waveFrameCount:d.frames()));
  QVariantList suggested;
  for (const auto& sc : meta.smart.suggestedCues) {
    if (suggested.size() >= 4) break;
    suggested.append(QVariantMap{
      {QStringLiteral("label"), QString::fromStdString(sc.label)},
      {QStringLiteral("frame"), static_cast<qint64>(sc.timeSec * 48000.0)},
      {QStringLiteral("timeSec"), sc.timeSec}
    });
  }
  m[QStringLiteral("suggestedCues")] = suggested;
  return m;
}

void StudioBackend::perform(const QVariantMap& cmd) {
  // Pad FX is local-only; Off remains available through admission locks.
  if(cmd.value(QStringLiteral("op")).toString()==QLatin1String("padFx")) {
    if(linkClientRequested_ || link_.status().value("role")==QLatin1String("client"))return;
    bool idOk=false,slotOk=false;
    const int id=cmd.value("id").toInt(&idOk),k=cmd.value("k").toInt(&slotOk);
    if(!idOk||!slotOk||id<0||id>=4||(k<0||k>7))return;
    const auto d=deckSnapshot(id);
    if(k==7){ghostManualActivity();submitControl({AudioControlOp::PadFx,id,7.,double(d.transportCueEpoch)});emit changed();return;}
    const auto state=deckTransportState(id);
    if(!state.value("padFxStart").toBool())return;
    ghostManualActivity();
    const double bpm=deckMeta_[id].smart.bpm;
    if(k==5) {
      if(!state.value("padFxHalfSpeed").toBool()){emit problem(QStringLiteral("Half Speed requires Key Lock off, known BPM and base speed at least 1×."));return;}
      AudioControlCommand half{AudioControlOp::PadFx,id,5.,double(d.transportCueEpoch),bpm,double(d.rate),true};
      half.transportRevision=d.transportRevision;
      submitControl(half);emit changed();return;
    }
    if(k==6) {
      if(!state.value("padFxBack").toBool())return;
      AudioControlCommand jump{AudioControlOp::PadFx,id,6.,double(d.transportCueEpoch),bpm,double(d.rate),true};
      jump.transportRevision=d.transportRevision;
      submitControl(jump);emit changed();return;
    }
    if(!BeatPadEcho::framesFor(k,bpm,d.rate,audioIo_.engineSnapshot().diagnostics.sampleRate)) {
      emit problem(QStringLiteral("Pad effect duration outside its supported range at this tempo."));return;
    }
    submitControl({AudioControlOp::PadFx,id,double(k),double(d.transportCueEpoch),bpm,double(d.rate),true});
    emit changed();return;
  }
  if (controlsLocked_) {
    if (cmd.value(QStringLiteral("op")).toString()==QLatin1String("match"))
      emit problem(QStringLiteral("Sync is unavailable while controls are locked."));
    return;
  }
  if (recoveryRestoring_) cancelRecoveryRestore();
  const int id = cmd.value(QStringLiteral("id")).toInt();
  const QString op = cmd.value(QStringLiteral("op")).toString();
  const int k = cmd.value(QStringLiteral("k")).toInt();
  const double v = cmd.value(QStringLiteral("value")).toDouble();
  if (!std::isfinite(v)) return;

  if(op==QLatin1String("echo") && (linkClientRequested_ || link_.status().value("role")==QLatin1String("client")))return;
  // A controller never falls through to local playback during pairing, reconnect
  // or a lost connection. The host remains the sole owner of remote playback.
  const auto linkStatus = link_.status();
  if (linkClientRequested_ || linkStatus.value("role") == QLatin1String("client")) {
    if (linkStatus.value("role") != QLatin1String("client") ||
        linkStatus.value("state").toInt() != static_cast<int>(LinkConnectionState::Connected)) return;
    const int deckMask = linkStatus.value("deckMask").toInt();
    const bool mixerOp = op == QLatin1String("level") || op == QLatin1String("curve") ||
        op == QLatin1String("splitCue") || op == QLatin1String("cueMix") || op == QLatin1String("automix");
    if (mixerOp && !linkStatus.value("allowMixer").toBool()) return;
    const int deck = op == QLatin1String("level") && k >= 2 ? (k - 2) / 4 : id;
    if (deck >= 0 && deck < 4 && !(deckMask & (1 << deck))) return;
    if (op == QLatin1String("wheel")) {
      // Release is not a seek/bend; the signed gesture speed is only for scratching.
      link_.sendJogEvent(id, cmd.value("drag").toBool(), cmd.value("bend").toDouble(), 0.0);
    } else if (op == QLatin1String("level") || op == QLatin1String("filter") || op == QLatin1String("tempo")) {
      link_.sendContinuousControl(cmd);
    } else {
      link_.sendCommand(cmd);
    }
    return;
  }

  if (op == QStringLiteral("level")) {
    if (k >= 0 && k < static_cast<int>(mixerValues_.size())) {
      mixerValues_[static_cast<std::size_t>(k)] = v;
      if (k == 0) {
        smart_.interruptForManualTakeover();
        setCurve(curveIdx_);
      } else if (k == 1) {
        submitManualControl({AudioControlOp::MasterGain,0,v});
      } else if (k >= 2) {
        const int dIdx = (k - 2) / 4;
        const int sub = (k - 2) % 4;
        if (dIdx >= 0 && dIdx < 4) {
          if (sub == 0) submitManualControl({AudioControlOp::Volume,dIdx,v});
          else {
            const float lo = static_cast<float>((mixerValues_[2 + dIdx * 4 + 1] - 1.0) * 18.0);
            const float md = static_cast<float>((mixerValues_[2 + dIdx * 4 + 2] - 1.0) * 18.0);
            const float hi = static_cast<float>((mixerValues_[2 + dIdx * 4 + 3] - 1.0) * 18.0);
            submitManualControl({AudioControlOp::Eq,dIdx,lo,md,hi});
          }
        }
      }
    }
    return;
  }
  if (op == QStringLiteral("splitCue")) { setSplitCue(v >= 0.5); return; }
  if (op == QStringLiteral("cueMix")) { setCueMix(v); return; }
  if (op == QStringLiteral("automix")) { setAutomix(v >= 0.5); return; }
  if (op == QStringLiteral("curve")) { setCurve(k); return; }

  if (id < 0 || id >= 4) return;
  if (op=="tempo") {
    recoveryLastTempoDeck_=id;
    recoveryLastTempoRate_=std::clamp(v,0.5,2.0);
    if (submitManualControl({AudioControlOp::Rate,id,v})) {
      // Do not restart on each move: sustained drags still get updates, and
      // the last move in every burst is followed by a notification.
      if (!tempoChangedTimer_->isActive()) tempoChangedTimer_->start();
    } else {
      // Safety/rejection feedback is never postponed.
      emit changed();
    }
    return;
  }
  const auto d=deckSnapshot(id);
  if (op=="play") {
    const bool wantPlay=v>=0.5;
    if (wantPlay && !d.frames()) {
      emit problem(QStringLiteral("Load a track on Deck %1 first.").arg(QChar('A'+id)));
      emit changed();return;
    }
    if(wantPlay && !ensurePlatformAudioForPlayback())return;
    if(wantPlay && previewDeck_==id)stopTransitionPreview();
    if(submitManualControl({AudioControlOp::Play,id,0,0,0,0,wantPlay}) && wantPlay && !d.playing && d.stream) {
      beginBackgroundDeckPlayback();
      updateTrack(deckMeta_[id].path,"play",true);
    }
  } else if(op=="seek")submitManualControl({AudioControlOp::SeekFraction,id,v});
  else if(op=="trim")submitManualControl({AudioControlOp::Trim,id,v});
  else if(op=="filter")submitManualControl({AudioControlOp::Filter,id,v});
  else if(op=="echo") {
    if (!d.frames() || d.cuePreviewOnly || (safeMode() && v>0.)) return;
    submitManualControl({AudioControlOp::Echo,id,v});
  }
  else if(op=="keyLock"){if(v>=0.5 && d.halfSpeedBusy()){emit problem(QStringLiteral("Use FX Off before Key Lock."));return;}submitManualControl({AudioControlOp::KeyLock,id,0,0,0,0,v>=0.5});}
  else if(op=="slip")submitManualControl({AudioControlOp::Slip,id,0,0,0,0,v>=0.5});
  else if(op=="reverse")submitManualControl({AudioControlOp::Reverse,id,0,0,0,0,v>=0.5});
  else if(op=="pfl")submitManualControl({AudioControlOp::Pfl,id,0,0,0,0,v>=0.5});
  else if(op=="match") {
    const int partner=id^1;
    const auto p=deckSnapshot(partner);
    if(d.halfSpeedBusy() || p.halfSpeedBusy()){emit problem(QStringLiteral("Use FX Off on both decks before Sync."));return;}
    for (const int deck:{id,partner}) {
      const auto current=deck==id?d:p;
      if (!current.frames()) {
        emit problem(QStringLiteral("Load a track on Deck %1 before Sync.").arg(QChar('A'+deck)));return;
      }
      if (!hasKnownTempo(deckMeta_[deck].smart)) {
        const auto state=deckTempoState(deck,current.frames());
        if (state==QLatin1String("pending"))
          emit problem(QStringLiteral("Deck %1 BPM is analyzing. Try Sync when analysis finishes.").arg(QChar('A'+deck)));
        else if (state==QLatin1String("queued"))
          emit problem(QStringLiteral("Deck %1 BPM is queued. Try Sync when analysis finishes.").arg(QChar('A'+deck)));
        else emit problem(QStringLiteral("Deck %1 BPM is unknown. Confirm its grid in Smart before Sync.").arg(QChar('A'+deck)));
        return;
      }
    }
    const double srcOffset=deckMeta_[partner].smart.beatOffsetSec;
    const double dstOffset=deckMeta_[id].smart.beatOffsetSec;
    const auto plan=RealtimeControlPlane::planMatch(d,p,srcOffset,dstOffset);
    using Failure=RealtimeControlPlane::MatchFailure;
    if (plan.failure==Failure::UnsafeTransport) {
      emit problem(QStringLiteral("Exit reverse, scratch, loop or private preview before Sync."));return;
    }
    if (plan.failure==Failure::RateRange) {
      emit problem(QStringLiteral("Sync tempo is outside the supported 0.5–2.0x range."));return;
    }
    if (plan.failure!=Failure::None) {
      emit problem(QStringLiteral("Sync is unavailable until both decks have valid loaded grids."));return;
    }
    if (submitManualControl({AudioControlOp::Match,id,srcOffset,dstOffset}) && !plan.phase)
      emit problem(d.keyLock!=p.keyLock
        ? QStringLiteral("Tempo matched only: mixed Key Lock has different output latency. Beat phase was not changed.")
        : QStringLiteral("Tempo matched only: no valid in-track beat alignment."));
  } else if(op=="loop") {
    auto loop=d;
    if(loop.loopEnabled)loop.loopEnabled=false;
    else if(hasKnownTempo(deckMeta_[id].smart) && loop.bpm>0 && loop.frames()) {
      const double frames=(60./loop.bpm)*std::clamp(k,1,64)*48000.;
      loop.loopStart=loop.playhead;loop.loopEnd=std::min(double(loop.frames()),loop.playhead+frames);
      loop.loopEnabled=loop.loopEnd>loop.loopStart+64.;
    }
    if(!d.loopEnabled && !loop.loopEnabled) return;
    if(submitManualControl({AudioControlOp::LoopSet,id,loop.loopStart,loop.loopEnd,0,0,loop.loopEnabled}))saveCues(id,&loop);
  } else if(op=="jump") {
    if (hasKnownTempo(deckMeta_[id].smart)) submitManualControl({AudioControlOp::JumpBeats,id,double(k)});
  }
  else if(op=="pad" && k>=0 && k<8) {
    auto& cue=deckMeta_[id].cues[std::size_t(k)];
    if(cue<0.){ghostManualActivity();cue=d.playhead;saveCues(id);}else submitManualControl({AudioControlOp::SeekFrame,id,cue});
  } else if(op=="clearCue" && k>=0 && k<8) {
    ghostManualActivity();
    deckMeta_[id].cues[std::size_t(k)]=-1.;saveCues(id);
  } else if(op=="sampler") {
    if(!ensurePlatformAudioForPlayback())return;
    soundboard_.triggerPad(k);
  } else if(op=="wheel") {
    submitManualControl({AudioControlOp::Scratch,id,cmd.value("bend").toDouble(),0,0,0,cmd.value("drag").toBool()});
  }
  emit changed();
}

QVariantMap StudioBackend::buildLinkSnapshot() const {
  QVariantList decks;
  for (int i = 0; i < 4; ++i) decks.append(state(i));
  QVariantList mix;
  for (double mv : mixerValues_) mix.append(mv);
  return QVariantMap{
    {"kind", "snapshot"},
    {"decks", decks},
    {"mixer", mix},
    {"libraryCount", library_.size()},
    {"safeMode", safeMode()},
    {"concertMode", concertMode_},
    {"curve", curveIdx_}
  };
}

QVariantMap StudioBackend::buildLinkDelta() const {
  QVariantList decks;
  for (int i = 0; i < 4; ++i) {
    const auto d=deckSnapshot(i);
    const auto& meta = deckMeta_[i];
    const auto sync = deckSyncState(i);
    const bool knownBpm=d.frames()>0 && hasKnownTempo(meta.smart);
    QVariantList cues;
    int mask = 0;
    for (int j = 0; j < 8; ++j) {
      if (meta.cues[j] >= 0) mask |= 1 << j;
      cues.append(meta.cues[j]);
    }
    decks.append(QVariantMap{
      {"id", i},
      {"frame", static_cast<qint64>(d.playhead)},
      {"count", static_cast<qint64>(d.frames())},
      {"speed", static_cast<double>(d.effectiveRate)}, {"baseSpeed", static_cast<double>(d.rate)}, {"halfSpeedBusy",d.halfSpeedBusy()},
      {"fxSlot",d.fxSlot},{"fxPendingSlot",d.fxPendingSlot},{"backJumpPending",d.backJumpPending},{"backJumpSerial",d.backJumpSerial},{"backJumpResult",d.backJumpResult},
      {"bpm", knownBpm ? meta.smart.bpm : 0.},
      {"bpmKnown",knownBpm},{"bpmPending",meta.tempoRefinementPending},
      {"bpmState",deckTempoState(i,d.frames())},
      {"beatFrame", knownBpm ? static_cast<qint64>(meta.smart.beatOffsetSec * 48000.0) : qint64(0)},
      {"ready", d.frames() > 0},
      {"playing", d.frames() > 0 && d.playing},
      {"decodeStatus",int(d.decodeStatus)},{"buffering",d.decodeStatus==PlaybackAvailability::Buffering},
      {"decodeFailed",d.decodeStatus==PlaybackAvailability::Failed},
      {"reverse", d.reverse}, {"slipMode", d.slipMode}, {"scratching", d.scratching},
      {"peak", static_cast<double>(d.peakMeter)},
      {"syncState", sync.value("state")}, {"syncLabel", sync.value("label")},
      {"loop", d.loopEnabled}, {"start", d.loopStart}, {"end", d.loopEnd},
      {"keyLock", d.keyLock}, {"pfl", d.pfl}, {"trim", d.trim},
      {"filter", d.filterPos}, {"echo", d.fxSend},
      {"splitCue", splitCue_}, {"cueMix", cueMix_}, {"automix", automix_},
      {"cueMask", mask}, {"cues", cues}
    });
  }
  QVariantList mix;
  for (double mv : mixerValues_) mix.append(mv);
  return QVariantMap{
    {"kind", "delta"}, {"decks", decks}, {"mixer", mix},
    {"crossfade", mixerValues_[0]}, {"master", mixerValues_[1]},
    {"curve", curveIdx_}, {"safeMode", safeMode()}, {"concertMode", concertMode_}
  };
}

QVariantMap StudioBackend::linkState() const {
  QVariantMap m = link_.status();
  if (linkClientRequested_ && m.value("role") != QLatin1String("client")) {
    // The worker's connection transition is asynchronous; never expose a local
    // deck during that brief interval.
    m["role"] = QStringLiteral("client");
    m["state"] = static_cast<int>(LinkConnectionState::Pairing);
    m["stateLabel"] = QStringLiteral("Pairing");
    m["deckMask"] = 0;
    m["allowMixer"] = false;
    m["allowLibrary"] = false;
  }
  m[QStringLiteral("assignment")] = m.value("mode", 0);
  return m;
}

QVariantMap StudioBackend::linkPairingInfo() const { return link_.pairingInfo(); }
QVariantList StudioBackend::linkDiscoveredHosts() const { return link_.discoveredHosts(); }
QVariantList StudioBackend::linkConnectedControllers() const { return link_.connectedControllers(); }
QVariantList StudioBackend::linkTrustedDevices() const { return link_.trustedDevices(); }
QVariantList StudioBackend::linkPendingApprovals() const { return link_.pendingApprovals(); }
QVariantMap StudioBackend::linkLatencyMetrics() const { return link_.latencyMetrics(); }
QVariantMap StudioBackend::linkRemoteState() const { return link_.remoteSessionState(); }
QVariantList StudioBackend::linkRemoteLibrary() const { return link_.remoteLibraryItems(); }

void StudioBackend::linkStartHost(int mode, const QString& sessionName, int port, bool requireApproval) {
  linkClientRequested_ = false;
  link_.startHost(mode, sessionName, static_cast<quint16>(std::clamp(port, 0, 65535)), requireApproval);
  link_.publishHostStateSnapshot(buildLinkSnapshot());
}
void StudioBackend::linkStopSession() { linkClientRequested_ = false; link_.stopSession(); }
void StudioBackend::linkRefreshPin() { link_.refreshPairingPin(); }
void StudioBackend::linkSetRequireApproval(bool require) { link_.setRequireApproval(require); }
void StudioBackend::linkApprovePending(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
  link_.approvePending(deviceId, deckMask, allowMixer, allowLibrary, allowTransfer);
}
void StudioBackend::linkRejectPending(const QString& deviceId) { link_.rejectPending(deviceId); }
void StudioBackend::linkAssignController(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer) {
  link_.setControllerAssignment(deviceId, deckMask, allowMixer, allowLibrary, allowTransfer);
}
void StudioBackend::linkDisconnectController(const QString& deviceId) { link_.disconnectController(deviceId); }
void StudioBackend::linkRevokeDevice(const QString& deviceId) { link_.revokeDevice(deviceId); }
void StudioBackend::linkRestoreDevice(const QString& deviceId) { link_.restoreDevice(deviceId); }
void StudioBackend::linkStartDiscovery() { link_.startDiscovery(); }
void StudioBackend::linkStopDiscovery() { link_.stopDiscovery(); }
void StudioBackend::prepareForRemoteControl() {
  if (linkClientRequested_) return;
  if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: remote controller mode"));
  releaseTransportCues();
  // Entering controller mode explicitly ends any local performance. A phone
  // must never output a second master mix while it is controlling the PC.
  for (auto& gen : generation_) ++gen;
  if (PlatformAudioSession::isAndroidPlatform() && audioSink_) {
    interruptPlatformAudio(QStringLiteral("Local playback paused for Phantom Link."));
    return;
  }
  stopTransitionPreview();
  if (automix_) endAutomix(QStringLiteral("Remote controller mode"));
  stopAllSamples();
  if (audioSource_) { setEmergencyMicMute(true); enableMicrophone(false); }
  if (recorder_.active()) stopMultitrackRecording();
  for (int i=0;i<4;++i) {
    submitControl({AudioControlOp::PauseRelease,i});
  }
}
void StudioBackend::linkConnectManual(const QString& ip, int port, const QString& pin, const QString& expectedFp, int mode) {
  const QString trimmedIp = ip.trimmed();
  if (!trimmedIp.isEmpty() && port >= 1 && port <= 65535) {
    prepareForRemoteControl();
    linkClientRequested_ = true;
  }
  link_.connectManual(trimmedIp, static_cast<quint16>(std::clamp(port, 0, 65535)), pin, expectedFp, mode);
  emit linkUpdated();
}
void StudioBackend::linkConnectQr(const QString& qrUri, int mode) {
  const auto info = PhantomLinkService::parseQrUri(qrUri);
  if (!info.value("ip").toString().isEmpty() && info.value("port").toInt() > 0 &&
      info.value("port").toInt() <= 65535) {
    prepareForRemoteControl();
    linkClientRequested_ = true;
  }
  link_.connectFromQrUri(qrUri, mode);
  emit linkUpdated();
}
void StudioBackend::linkReconnect() {
  link_.reconnectNow();
  emit linkUpdated();
}
void StudioBackend::linkSendJog(int deckIdx, bool touching, double velocity, double bend) {
  link_.sendJogEvent(deckIdx, touching, velocity, bend);
}
void StudioBackend::linkBrowseRemoteLibrary(const QString& query, int offset, int limit) {
  link_.requestLibraryBrowse(query, offset, limit);
}
void StudioBackend::linkLoadRemoteTrack(int deckIdx, const QString& canonicalPath) {
  link_.requestTrackLoad(deckIdx, canonicalPath);
}
void StudioBackend::linkRequestTrackTransfer(const QString& canonicalPath, const QString& saveDir) {
  link_.requestTrackTransfer(canonicalPath, saveDir);
}

// ---- Concert Mode, Mic Mixer & Plugin Rack ----
bool StudioBackend::enableMicrophone(bool on, int inputDeviceIndex, bool confirmed) {
  if (on && !confirmed) { emit problem("Confirm the microphone route first."); return false; }
  if (!on) {
    const bool hadInput=audioIo_.inputActive.exchange(false,std::memory_order_acq_rel) || bool(audioSource_);
    if (audioSource_) { audioSource_->stop(); audioSource_.reset(); }
    micSourceIo_ = nullptr;
    if(hadInput) audioIo_.clearInput();
    vocal_=VocalAdvisor{};
    emit concertUpdated();
    return true;
  }
#ifdef Q_OS_ANDROID
  if (platformBackground_) return false;
  const QMicrophonePermission micPermission;
  const Qt::PermissionStatus status=qApp->checkPermission(micPermission);
  if (status!=Qt::PermissionStatus::Granted) {
    if (status==Qt::PermissionStatus::Undetermined && !micPermissionPending_) {
      micPermissionPending_=true;
      qApp->requestPermission(micPermission,this,[this](const QPermission& result) {
        micPermissionPending_=false;
        emit problem(result.status()==Qt::PermissionStatus::Granted
          ? QStringLiteral("Microphone permission granted. Confirm the input route again to enable it.")
          : QStringLiteral("Microphone permission denied. You may grant it in Android Settings."));
        emit concertUpdated();
      });
    } else if (status==Qt::PermissionStatus::Denied) {
      emit problem(QStringLiteral("Microphone permission denied. Grant it in Android Settings."));
    }
    return false;
  }
#endif
  if (!ensurePlatformAudioForPlayback()) return false;
  if (!audioSink_) { emit problem("Start an output before opening the microphone."); return false; }
  if (inputList_.isEmpty()) {
    emit problem(QStringLiteral("No physical microphone input device detected."));
    return false;
  }
  const int idx = inputDeviceIndex >= 0 ? std::clamp(inputDeviceIndex, 0, static_cast<int>(inputList_.size()) - 1) : 0;
  if (audioSource_) { emit problem(QStringLiteral("Disconnect the current microphone before changing input.")); return false; }
  const auto& inputDevice=inputList_[idx];
  const auto preferred=inputDevice.preferredFormat();
  QAudioFormat fmt;
  // Favor mono 48 kHz, then the device's native rate/sample type. Channel 1
  // is the sole live microphone path; the adapter handles native PCM and rate.
  const auto choose=[&](int sampleRate, int channels, QAudioFormat::SampleFormat sampleFormat) {
    QAudioFormat candidate;
    candidate.setSampleRate(sampleRate);
    candidate.setChannelCount(channels);
    candidate.setSampleFormat(sampleFormat);
    if (!fmt.isValid() && sampleRate>=8000 && sampleRate<=192000 && channels>=1 &&
        inputDevice.isFormatSupported(candidate)) fmt=candidate;
  };
  for (int rate:{48000,preferred.sampleRate(),44100}) {
    for (int channels:{1,2,preferred.channelCount()}) {
      for (auto sampleFormat:{QAudioFormat::Float,QAudioFormat::Int16,QAudioFormat::Int32,QAudioFormat::UInt8})
        choose(rate,channels,sampleFormat);
    }
  }
  if (!fmt.isValid()) {
    emit problem(QStringLiteral("No supported PCM input format for this microphone."));
    return false;
  }
  inputId_=inputDevice.id();
  audioSource_ = std::make_unique<QAudioSource>(inputDevice, fmt);
  micSourceIo_ = audioSource_->start();
  if (micSourceIo_ && audioSource_->error()==QtAudio::NoError) {
    audioIo_.inputActive=true;
    auto converter=std::make_shared<MicInputAdapter>(fmt);
    connect(micSourceIo_, &QIODevice::readyRead, this, [this,converter]() {
      if (!micSourceIo_) return;
      const auto samples=converter->consume(micSourceIo_->readAll());
      if (!samples.empty()) {
        audioIo_.pushLiveMicBlock(samples.data(),samples.size());
        vocal_.push(samples.data(),samples.size());
      }
    });
    QAudioSource* source=audioSource_.get();
    connect(source,&QAudioSource::stateChanged,this,[this,source](QtAudio::State state) {
      // Queued to avoid destroying sender during an audio-system callback.
      if (audioSource_.get()==source && state==QtAudio::StoppedState &&
          source->error()!=QtAudio::NoError) {
        enableMicrophone(false);
        setEmergencyMicMute(true);
        emit problem(QStringLiteral("Microphone input stopped unexpectedly. Check its route."));
      }
    },Qt::QueuedConnection);
  } else {
    micSourceIo_=nullptr;
    audioSource_.reset();
    emit problem(QStringLiteral("Could not open microphone."));
  }
  emit concertUpdated();
  return micSourceIo_ != nullptr;
}

void StudioBackend::setMicGain(int ch, double gain01) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return;
  submitControl({AudioControlOp::MicGain,ch,gain01});
  emit concertUpdated();
}

void StudioBackend::setMicMute(int ch, bool muted) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return;
  submitControl({AudioControlOp::MicMute,ch,0,0,0,0,muted});
  emit concertUpdated();
}

void StudioBackend::setMicMonitor(int ch, bool enabled) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return;
  submitControl({AudioControlOp::MicMonitor,ch,0,0,0,0,enabled});
  emit concertUpdated();
}

void StudioBackend::setMicEq(int ch, double hpfHz, double lowDb, double midDb, double highDb) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return;
  submitControl({AudioControlOp::MicEq,ch,hpfHz,lowDb,midDb,highDb});
  emit concertUpdated();
}

QStringList StudioBackend::micPresets() const {
  return {
    QStringLiteral("Clean Voice"), QStringLiteral("Professional MC"), QStringLiteral("Concert Vocals"),
    QStringLiteral("Radio Announcer"), QStringLiteral("Karaoke"), QStringLiteral("Podcast"),
    QStringLiteral("Deep Voice"), QStringLiteral("Live Hall"), QStringLiteral("Festival Hype"),
    QStringLiteral("Clean Vocal"), QStringLiteral("Live Singer"), QStringLiteral("Rap Vocal"),
    QStringLiteral("Radio Voice"), QStringLiteral("Festival Announcer"), QStringLiteral("Studio Vocal"),
    QStringLiteral("Concert Hall"), QStringLiteral("Reggae Dub"), QStringLiteral("Custom")
  };
}

void StudioBackend::applyMicPreset(int ch, const QString& presetName) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return;
  if (audioSource_) { emit problem("Disconnect live input before replacing its plugin chain."); return; }
  const QMap<QString,QString> names{{"Clean Vocal","Clean Voice"},{"Live Singer","Concert Vocals"},
    {"Radio Voice","Radio Announcer"},{"Festival Announcer","Festival Hype"},{"Concert Hall","Live Hall"},
    {"Studio Vocal","Podcast"},{"Rap Vocal","Professional MC"},{"Reggae Dub","Karaoke"}};
  audioIo_.beginDeckChange();
  auto& mic=engine_.mic(ch);
  auto gain=mic.gain.target();
  engine_.applyMicPreset(ch,names.value(presetName,presetName).toStdString());
  mic.gain.setTarget(std::min(gain,0.55f));
  if (presetName=="Reggae Dub") {
    auto* delay=mic.rack.pluginAt(1);
    if (delay) { delay->setParam("timeMs",375); delay->setParam("feedback",0.48f); delay->setParam("wet",0.28f); }
  }
  if (presetName=="Rap Vocal") engine_.setMicEq(ch,90,-1,2,1);
  audioIo_.endDeckChange();
  emit concertUpdated();
}

QVariantList StudioBackend::builtInPlugins() const {
  QVariantList out;
  for (const auto& info : listBuiltInPlugins()) {
    QVariantMap m;
    m[QStringLiteral("id")] = QString::fromStdString(info.id);
    m[QStringLiteral("name")] = QString::fromStdString(info.name);
    m[QStringLiteral("category")] = info.category == PluginCategory::Vocal ? QStringLiteral("vocal")
                                  : (info.category == PluginCategory::Protection ? QStringLiteral("protection") : QStringLiteral("creative"));
    m[QStringLiteral("latencySamples")] = static_cast<int>(info.latencySamples);
    out.append(m);
  }
  return out;
}

QVariantList StudioBackend::micRackSlots(int ch) const {
  QVariantList out;
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return out;
  const auto& rack = const_cast<AudioEngine&>(engine_).mic(static_cast<std::size_t>(ch)).rack;
  for (std::size_t i = 0; i < rack.count(); ++i) {
    auto* p = const_cast<PluginRack&>(rack).pluginAt(i);
    if (!p) continue;
    QVariantMap m;
    m[QStringLiteral("id")] = QString::fromStdString(p->info().id);
    m[QStringLiteral("name")] = QString::fromStdString(p->info().name);
    m["latency"]=int(p->info().latencySamples);
    m[QStringLiteral("bypass")] = p->bypassed();
    out.append(m);
  }
  return out;
}

bool StudioBackend::micAddPlugin(int ch, const QString& pluginId) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics)) return false;
  if (audioSource_) { emit problem("Disconnect live input before changing the rack order."); return false; }
  audioIo_.beginDeckChange();
  const bool ok = engine_.mic(static_cast<std::size_t>(ch)).rack.addPlugin(pluginId.toStdString()) >= 0;
  audioIo_.endDeckChange();
  emit concertUpdated();
  return ok;
}

bool StudioBackend::micMovePlugin(int ch, int fromIdx, int toIdx) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics) || fromIdx < 0 || toIdx < 0) return false;
  if (audioSource_) { emit problem("Disconnect live input before changing the rack order."); return false; }
  audioIo_.beginDeckChange();
  const bool ok = engine_.mic(static_cast<std::size_t>(ch)).rack.movePlugin(static_cast<std::size_t>(fromIdx), static_cast<std::size_t>(toIdx));
  audioIo_.endDeckChange();
  emit concertUpdated();
  return ok;
}

bool StudioBackend::micRemovePlugin(int ch, int idx) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics) || idx < 0) return false;
  if (audioSource_) { emit problem("Disconnect live input before changing the rack order."); return false; }
  audioIo_.beginDeckChange();
  const bool ok = engine_.mic(static_cast<std::size_t>(ch)).rack.removePlugin(static_cast<std::size_t>(idx));
  audioIo_.endDeckChange();
  emit concertUpdated();
  return ok;
}

void StudioBackend::micSetPluginBypass(int ch, int idx, bool bypassed) {
  if (ch < 0 || ch >= static_cast<int>(AudioEngine::kMaxMics) || idx < 0) return;
  if (auto* p = engine_.mic(static_cast<std::size_t>(ch)).rack.pluginAt(static_cast<std::size_t>(idx))) {
    // Bypass is lock-free std::atomic<bool>; never stalls audio callback.
    p->setBypass(bypassed);
    emit concertUpdated();
  }
}

void StudioBackend::setTalkover(bool enabled, double sensDb, double depthDb, double attMs, double relMs, bool freqSel, bool overrideOn) {
  TalkoverConfig tc;
  tc.enabled = enabled;
  tc.sensitivityDb = static_cast<float>(sensDb);
  tc.depthDb = static_cast<float>(depthDb);
  tc.attackMs = static_cast<float>(attMs);
  tc.releaseMs = static_cast<float>(relMs);
  tc.frequencySelective = freqSel;
  tc.manualOverride = overrideOn;
  AudioControlCommand control{AudioControlOp::Talkover};control.talkover=tc;submitControl(control);
  emit concertUpdated();
}

void StudioBackend::triggerSampler(int padIdx) {
  if (controlsLocked_) return;
  soundboard_.triggerPad(padIdx);
}

void StudioBackend::setSoundboardVolume(double vol01) {
  soundboard_.setVolume(static_cast<float>(std::clamp(vol01, 0.0, 1.0)));
  emit concertUpdated();
}

void StudioBackend::stopAllSamples() {
  soundboard_.stopAll();
  soundcheck_.stopTestTone();
  emit concertUpdated();
}

QStringList StudioBackend::concertScenes() const {
  QStringList out;
  if (!catalog_) return out;
  sqlite3_stmt* stmt{};
  if (sqlite3_prepare_v2(catalog_, "SELECT name FROM concert_scenes_v1 ORDER BY name", -1, &stmt, nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      out.append(QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))));
    }
  }
  sqlite3_finalize(stmt);
  return out;
}

bool StudioBackend::saveConcertScene(const QString& name) {
  const QString trimmed = name.trimmed().left(80);
  if (trimmed.isEmpty() || !catalog_) return false;
  const auto& rack = engine_.mic(0).rack;
  const auto m0=audioIo_.engineSnapshot().mics[0];
  QVariantList rackList;
  for (std::size_t i = 0; i < rack.count(); ++i) {
    if (auto* p = const_cast<PluginRack&>(rack).pluginAt(i)) {
      rackList.append(QVariantMap{{"id", QString::fromStdString(p->info().id)}, {"bypass", p->bypassed()}});
    }
  }
  QVariantMap scene{
    {"mic0Gain", std::min(0.85f, m0.gain)},
    {"mic0Hpf", m0.hpfHz},
    {"mic0Low", m0.eqLowDb},
    {"mic0Mid", m0.eqMidDb},
    {"mic0High", m0.eqHighDb},
    {"mic0Rack", rackList},
    {"soundboardVolume", soundboard_.volume()},
    {"safeMode", safeMode()},
  };
  sqlite3_stmt* stmt{};
  if (sqlite3_prepare_v2(catalog_, "INSERT OR REPLACE INTO concert_scenes_v1 VALUES(?,?)", -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_text(stmt, 1, trimmed.toUtf8(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt, 2, QJsonDocument::fromVariant(scene).toJson(QJsonDocument::Compact), -1, SQLITE_TRANSIENT);
  const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
  sqlite3_finalize(stmt);
  if (ok) emit concertUpdated();
  return ok;
}

bool StudioBackend::recallConcertScene(const QString& name) {
  if (name.isEmpty() || !catalog_) return false;
  sqlite3_stmt* stmt{};
  if (sqlite3_prepare_v2(catalog_, "SELECT data FROM concert_scenes_v1 WHERE name=?", -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_text(stmt, 1, name.toUtf8(), -1, SQLITE_TRANSIENT);
  QVariantMap scene;
  bool found = false;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    scene = QJsonDocument::fromJson(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0))).toVariant().toMap();
    found = !scene.isEmpty();
  }
  sqlite3_finalize(stmt);
  if (!found) return false;

  // Safe recall: smoothed conservative gain, never stops active deck playback.
  const float safeGain = std::clamp(scene.value("mic0Gain", 0.5).toFloat(), 0.0f, 0.85f);
  submitControl({AudioControlOp::MicGain,0,safeGain});
  submitControl({AudioControlOp::MicEq,0,scene.value("mic0Hpf",85.).toDouble(),scene.value("mic0Low",0.).toDouble(),
                 scene.value("mic0Mid",0.).toDouble(),scene.value("mic0High",0.).toDouble()});
  soundboard_.setVolume(std::clamp(scene.value("soundboardVolume", 0.75).toFloat(), 0.0f, 1.0f));
  if (!audioSource_ && scene.contains("mic0Rack")) {
    audioIo_.beginDeckChange();
    auto& rack = engine_.mic(0).rack;
    rack.clear();
    for (const auto& item : scene.value("mic0Rack").toList()) {
      const auto m = item.toMap();
      const int idx = rack.addPlugin(m.value("id").toString().toStdString());
      if (idx >= 0 && rack.pluginAt(idx)) rack.pluginAt(idx)->setBypass(m.value("bypass").toBool());
    }
    audioIo_.endDeckChange();
  }
  emit concertUpdated();
  return true;
}

bool StudioBackend::deleteConcertScene(const QString& name) {
  if (name.isEmpty() || !catalog_) return false;
  sqlite3_stmt* stmt{};
  if (sqlite3_prepare_v2(catalog_, "DELETE FROM concert_scenes_v1 WHERE name=?", -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_text(stmt, 1, name.toUtf8(), -1, SQLITE_TRANSIENT);
  const bool ok = sqlite3_step(stmt) == SQLITE_DONE;
  sqlite3_finalize(stmt);
  if (ok) emit concertUpdated();
  return ok;
}

// ---- Soundcheck, Smart Engine, Multitrack Recorder & Diagnostics ----
void StudioBackend::soundcheckActivateTone(int target, double freqHz, double levelDb) {
  if (!ensurePlatformAudioForPlayback()) return;
  soundcheck_.activateTestTone(static_cast<TestToneTarget>(std::clamp(target, 0, 6)),
                               static_cast<float>(freqHz),
                               static_cast<float>(levelDb));
  emit concertUpdated();
}

void StudioBackend::soundcheckStopTone() {
  soundcheck_.stopTestTone();
  emit concertUpdated();
}

QVariantMap StudioBackend::soundcheckStatus() {
  soundcheck_.checkRecordingStorage(QDir::tempPath().toStdString());
  const auto st = soundcheck_.status(audioIo_.engineSnapshot().diagnostics);
  QVariantMap m;
  m[QStringLiteral("testToneActive")] = st.testToneActive;
  m[QStringLiteral("testToneDb")] = st.testToneDb;
  m[QStringLiteral("backgroundNoiseFloorDb")] = st.backgroundNoiseFloorDb;
  m[QStringLiteral("feedbackRiskWarning")] = st.feedbackRiskWarning;
  m[QStringLiteral("masterHeadroomDb")] = st.masterHeadroomDb;
  m[QStringLiteral("totalPluginLatencyMs")] = st.totalPluginLatencyMs;
  m[QStringLiteral("availableStorageMb")] = static_cast<double>(st.availableStorageBytes) / (1024.0 * 1024.0);
  m[QStringLiteral("storageAdequate")] = st.storageAdequate;
  return m;
}

bool StudioBackend::soundcheckSaveVenue(const QString& venueName) {
  VenueProfile vp;
  vp.name = venueName.isEmpty() ? "Default Venue" : venueName.toStdString();
  vp.sampleRate = audioIo_.engineSnapshot().diagnostics.sampleRate;
  vp.bufferSize = audioIo_.engineSnapshot().diagnostics.bufferSize;
  vp.mic0Gain = audioIo_.engineSnapshot().mics[0].gain;
  vp.mic0HpfHz = audioIo_.engineSnapshot().mics[0].hpfHz;
  const QString path = QDir::tempPath() + QStringLiteral("/djfila_venue_") + QString::fromStdString(vp.name) + QStringLiteral(".cfg");
  return soundcheck_.saveVenueProfile(path.toStdString(), vp);
}

void StudioBackend::setSmartMode(int modeIdx) {
  if (ghostEnabled_ && modeIdx!=2) stopGhostMix(QStringLiteral("Ghost Mix off: manual Smart mode"));
  if (automix_ && modeIdx!=2) endAutomix("Manual takeover");
  smart_.setMode(static_cast<SmartMode>(std::clamp(modeIdx, 0, 2)));
  emit changed();
}

QVariantList StudioBackend::smartRecommendations(int deckIdx) {
  QVariantList out;
  if (deckIdx < 0 || deckIdx >= 4) return out;
  const auto& active = deckMeta_[deckIdx].smart;
  QSet<QString> loadedPaths;
  for (int i = 0; i < 4; ++i) {
    if (!deckMeta_[i].path.isEmpty()) loadedPaths.insert(deckMeta_[i].path);
  }
  const auto recs = SmartEngine::recommendNextTracks(active, smart_.listCachedTracks());
  for (const auto& r : recs) {
    const QString path = QString::fromStdString(r.track.trackId);
    if (dismissedRecs_.contains(path) || loadedPaths.contains(path)) continue;
    QVariantMap indexed;
    for (const auto& item:library_) if(item.toMap().value("path").toString()==path) { indexed=item.toMap();break; }
    const QString copy=indexed.value("localCopy").toString();
    const bool useCopy=QFileInfo(copy).isFile();
    const bool discovered=!useCopy && indexed.value("sourceKind").toString()==QLatin1String("mediastore") &&
        indexed.value("exists",false).toBool();
    const QFileInfo media(useCopy?copy:path);
    if (!discovered && !media.isFile()) continue;
    const QString signature=discovered ? QStringLiteral("preview8-")+indexed.value("indexSignature").toString()
        : QString("preview8-%1-%2").arg(media.size()).arg(media.lastModified().toMSecsSinceEpoch());
    if (QString::fromStdString(r.track.signature)!=signature) continue;
    QVariantMap m;
    m[QStringLiteral("path")] = path;
    m[QStringLiteral("name")] = QString::fromStdString(r.track.name);
    m[QStringLiteral("bpm")] = r.track.bpm;
    m[QStringLiteral("camelot")] = QString::fromStdString(r.track.camelot);
    m[QStringLiteral("energy")] = r.track.energy;
    m[QStringLiteral("score")] = r.score;
    m[QStringLiteral("reason")] = QString::fromStdString(r.reason);
    out.append(m);
    if (out.size() >= 3) break;
  }
  // If fewer than 3 cached tracks exist, supplement from indexed local library catalog
  if (out.size() < 3) {
    QSet<QString> used;
    for (const auto& item : out) used.insert(item.toMap().value("path").toString());
    for (const auto& row : library_) {
      if (out.size() >= 3) break;
      const auto e = row.toMap();
      const QString p = e.value("path").toString();
      const bool available=e.value("sourceKind").toString()==QLatin1String("mediastore") ||
          QFileInfo(e.value("localCopy").toString()).isFile() || QFileInfo(p).isFile();
      if (p.isEmpty() || !e.value("exists", true).toBool() || !available || loadedPaths.contains(p) ||
          dismissedRecs_.contains(p) || used.contains(p)) continue;
      const double bpm = e.value("bpm").toDouble();
      const double diff = (active.bpm > 0 && bpm > 0) ? std::abs(bpm - active.bpm) : 0.0;
      const QString reason = bpm > 0
          ? QStringLiteral("%1 BPM (%2%3 BPM)").arg(bpm, 0, 'f', 1).arg(bpm >= active.bpm ? "+" : "-").arg(diff, 0, 'f', 1)
          : QStringLiteral("Ready in local library");
      out.append(QVariantMap{
        {"path", p},
        {"name", e.value("name").toString()},
        {"bpm", bpm},
        {"camelot", e.value("camelot").toString()},
        {"energy", e.value("energy").toDouble()},
        {"score", (active.bpm>0 && bpm>0) ? std::clamp(100.0 - diff * 4.0, 0.0, 100.0) : 0.0},
        {"reason", reason}
      });
      used.insert(p);
    }
  }
  return out;
}

void StudioBackend::dismissRecommendation(const QString& path) {
  if (path.isEmpty()) return;
  dismissedRecs_.insert(path);
  emit changed();
}

void StudioBackend::clearDismissedRecommendations() {
  dismissedRecs_.clear();
  emit changed();
}

QVariantMap StudioBackend::analysisProfile(int id) const {
  if (id<0 || id>=4) return {};
  return deckMeta_[id].profile;
}

bool StudioBackend::correctGrid(int id,double bpm,double offsetMs) {
  if (id<0 || id>=4 || !std::isfinite(bpm) || !std::isfinite(offsetMs) ||
      bpm<40 || bpm>260 || offsetMs<0 || offsetMs>60000/bpm || deckSnapshot(id).playing) return false;
  auto& meta=deckMeta_[id];
  if (meta.path.isEmpty() || !deckSnapshot(id).stream) return false;
  ghostManualActivity();
  meta.smart=smart_.applyManualOverride(meta.path.toStdString(),bpm,"",offsetMs/1000);
  submitControl({AudioControlOp::Bpm,id,bpm});
  for (auto& row:library_) {
    auto entry=row.toMap();
    if (entry["path"]!=meta.path) continue;
    entry["bpm"]=bpm;
    entry["status"]="Manual grid";
    row=entry;
    saveEntry(entry);
    break;
  }
  emit catalogChanged();
  ++meta.mediaRevision;
  emit changed();
  return true;
}

bool StudioBackend::halfBpm(int id) {
  if (id < 0 || id >= 4 || deckSnapshot(id).frames() == 0 || !hasKnownTempo(deckMeta_[id].smart)) return false;
  const double cur = deckMeta_[id].smart.bpm;
  const double next = cur * 0.5;
  if (next < 40.0 || next > 260.0) return false;
  ghostManualActivity();
  auto& meta = deckMeta_[id];
  submitControl({AudioControlOp::Bpm,id,next});
  meta.smart.bpm = static_cast<float>(next);
  meta.smart.manualOverride = true;
  meta.smart.bpmConfidence = 1.0f;
  if (!meta.path.isEmpty()) {
    meta.smart = smart_.applyManualOverride(meta.path.toStdString(), next, "", meta.smart.beatOffsetSec);
    for (auto& row : library_) {
      auto entry = row.toMap();
      if (entry["path"] != meta.path) continue;
      entry["bpm"] = next;
      entry["status"] = "Manual grid";
      row = entry;
      saveEntry(entry);
      break;
    }
    emit catalogChanged();
  }
  ++meta.mediaRevision;
  emit changed();
  return true;
}

bool StudioBackend::doubleBpm(int id) {
  if (id < 0 || id >= 4 || deckSnapshot(id).frames() == 0 || !hasKnownTempo(deckMeta_[id].smart)) return false;
  const double cur = deckMeta_[id].smart.bpm;
  const double next = cur * 2.0;
  if (next < 40.0 || next > 260.0) return false;
  ghostManualActivity();
  auto& meta = deckMeta_[id];
  submitControl({AudioControlOp::Bpm,id,next});
  meta.smart.bpm = static_cast<float>(next);
  meta.smart.manualOverride = true;
  meta.smart.bpmConfidence = 1.0f;
  if (!meta.path.isEmpty()) {
    meta.smart = smart_.applyManualOverride(meta.path.toStdString(), next, "", meta.smart.beatOffsetSec);
    for (auto& row : library_) {
      auto entry = row.toMap();
      if (entry["path"] != meta.path) continue;
      entry["bpm"] = next;
      entry["status"] = "Manual grid";
      row = entry;
      saveEntry(entry);
      break;
    }
    emit catalogChanged();
  }
  ++meta.mediaRevision;
  emit changed();
  return true;
}

bool StudioBackend::setDownbeatHere(int id) {
  if (id < 0 || id >= 4 || deckSnapshot(id).frames() == 0 || !hasKnownTempo(deckMeta_[id].smart)) return false;
  auto& meta = deckMeta_[id];
  const double bpm = meta.smart.bpm;
  const double beatSec = 60.0 / bpm;
  const double curSec = deckSnapshot(id).playhead / 48000.0;
  const double offsetSec = std::fmod(curSec, beatSec);
  ghostManualActivity();
  meta.smart.beatOffsetSec = offsetSec;
  meta.smart.manualOverride = true;
  meta.smart.bpmConfidence = 1.0f;
  if (!meta.path.isEmpty()) {
    meta.smart = smart_.applyManualOverride(meta.path.toStdString(), bpm, "", offsetSec);
  }
  ++meta.mediaRevision;
  emit changed();
  return true;
}

bool StudioBackend::nudgeGrid(int id, double deltaMs) {
  if (id < 0 || id >= 4 || deckSnapshot(id).frames() == 0 || !std::isfinite(deltaMs) ||
      !hasKnownTempo(deckMeta_[id].smart)) return false;
  auto& meta = deckMeta_[id];
  const double bpm = meta.smart.bpm;
  const double beatSec = 60.0 / bpm;
  const double nextOff = std::fmod(std::fmod(meta.smart.beatOffsetSec + deltaMs / 1000.0, beatSec) + beatSec, beatSec);
  ghostManualActivity();
  meta.smart.beatOffsetSec = nextOff;
  meta.smart.manualOverride = true;
  if (!meta.path.isEmpty()) {
    meta.smart = smart_.applyManualOverride(meta.path.toStdString(), bpm, "", nextOff);
  }
  ++meta.mediaRevision;
  emit changed();
  return true;
}

QVariantMap StudioBackend::deckSyncState(int deckIdx) const {
  QVariantMap m{{"state", 0}, {"label", QStringLiteral("Off")}, {"bpmDelta", 0.0}, {"beatPhaseMs", 0.0}, {"phrasePhaseMs", 0.0}};
  if (deckIdx < 0 || deckIdx >= 4) return m;
  const int partner = deckIdx ^ 1;
  const auto d=deckSnapshot(deckIdx);
  const auto p=deckSnapshot(partner);
  if (d.frames() == 0 || p.frames() == 0 || d.bpm < 20.0f || p.bpm < 20.0f ||
      !hasKnownTempo(deckMeta_[deckIdx].smart) || !hasKnownTempo(deckMeta_[partner].smart)) return m;

  if(d.halfSpeedBusy() || p.halfSpeedBusy())return m;
  const double effD = static_cast<double>(d.bpm) * d.effectiveRate;
  const double effP = static_cast<double>(p.bpm) * p.effectiveRate;
  const double bpmDelta = std::abs(effD - effP);
  m["bpmDelta"] = bpmDelta;
  if (bpmDelta > 0.15) return m;
  const auto plan=RealtimeControlPlane::planMatch(d,p,deckMeta_[partner].smart.beatOffsetSec,
                                                   deckMeta_[deckIdx].smart.beatOffsetSec);
  if (plan.failure!=RealtimeControlPlane::MatchFailure::None || !plan.phase) {
    m["state"]=1;m["label"]=QStringLiteral("Tempo");return m;
  }

  // Tempo is matched; now verify actual beat & 8-bar phrase phase from authoritative audio playheads.
  const double beatSec = 60.0 / effP;
  const double dSec = (d.playhead / 48000.0 - deckMeta_[deckIdx].smart.beatOffsetSec) * d.bpm / effP;
  const double pSec = (p.playhead / 48000.0 - deckMeta_[partner].smart.beatOffsetSec) * p.bpm / effP;
  auto wrapErrMs = [](double a, double b, double period) {
    const double pa = std::fmod(std::fmod(a, period) + period, period);
    const double pb = std::fmod(std::fmod(b, period) + period, period);
    double diff = std::abs(pa - pb);
    if (diff > period * 0.5) diff = period - diff;
    return diff * 1000.0;
  };
  const double beatErrMs = wrapErrMs(dSec, pSec, beatSec);
  const double phraseErrMs = wrapErrMs(dSec, pSec, beatSec * 32.0);
  m["beatPhaseMs"] = beatErrMs;
  m["phrasePhaseMs"] = phraseErrMs;

  if (beatErrMs <= 25.0 && phraseErrMs <= 50.0) {
    m["state"] = 3;
    m["label"] = QStringLiteral("Phrase");
  } else if (beatErrMs <= 25.0) {
    m["state"] = 2;
    m["label"] = QStringLiteral("Beat");
  } else {
    m["state"] = 1;
    m["label"] = QStringLiteral("Tempo");
  }
  return m;
}

bool StudioBackend::startTransitionPreview(int fromDeck, int toDeck) {
  Q_UNUSED(fromDeck);
  if (toDeck < 0 || toDeck >= 4) return false;
  if (previewDeck_ == toDeck) return true;
  if (controlsLocked_ || concertMode_ || automix_ || recoveryRestoring_ || platformBackground_ ||
      linkClientRequested_ || link_.status().value("role") == QLatin1String("client")) {
    emit problem(QStringLiteral("Private preview is unavailable while controls are locked or another performance workflow is active."));
    return false;
  }
  if (!audioIo_.hasIndependentCueRoute() && !audioIo_.hasSplitCueRoute()) {
    emit problem(QStringLiteral("Route an independent headphone pair, or explicitly configure stereo Split Cue, before private preview."));
    return false;
  }
  // A stale GUI snapshot can still say "paused" while the render thread
  // drains a queued Play. Inspect the actual deck under a non-blocking edit
  // lease; never wait for the sink, never drain or apply commands here.
  if (audioIo_.hasPendingControls() || !audioIo_.tryEdit()) {
    emit problem(QStringLiteral("Audio controls are settling. Try private preview again when ready."));
    return false;
  }
  const bool pending=audioIo_.hasPendingControls();
  const auto d=RealtimeControlPlane::capture(engine_).decks[std::size_t(toDeck)];
  audioIo_.endDeckChange();
  if (pending) {
    emit problem(QStringLiteral("Audio controls are settling. Try private preview again when ready."));
    return false;
  }
  if (d.frames() == 0) {
    emit problem(QStringLiteral("Load a track on Deck %1 before previewing.").arg(QChar('A' + toDeck)));
    return false;
  }
  if (d.playing || d.scratching || d.cuePreviewOnly) {
    emit problem(QStringLiteral("Pause Deck %1 before private preview. The playing deck was not changed.").arg(QChar('A' + toDeck)));
    return false;
  }
  // Only replace an existing preview after the new target passes every guard.
  if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: private preview"));
  if (previewDeck_ >= 0) stopTransitionPreview();
  previewDeck_ = toDeck;
  previewPrevPlaying_ = d.playing;
  previewPrevPfl_ = d.pfl;
  previewPrevPlayhead_ = d.playhead;

  const bool hasCue=!deckMeta_[toDeck].smart.suggestedCues.empty();
  const double frame=hasCue?deckMeta_[toDeck].smart.suggestedCues.front().timeSec*48000.:0.;
  if(!submitControl({AudioControlOp::PreviewStart,toDeck,frame,0,0,0,hasCue})) {previewDeck_=-1;return false;}
  emit changed();
  return true;
}

void StudioBackend::stopTransitionPreview() {
  if (previewDeck_ < 0 || previewDeck_ >= 4) return;
  submitControl({AudioControlOp::PreviewRestore,previewDeck_,previewPrevPlayhead_,0,0,0,previewPrevPlaying_ && deckSnapshot(previewDeck_).decodeStatus!=PlaybackAvailability::Failed,previewPrevPfl_});
  previewDeck_ = -1;
  emit changed();
}

QVariantList StudioBackend::actionableAlerts() const {
  QVariantList alerts;
  auto push = [&](const QString& id, const QString& severity, const QString& text) {
    if (dismissedAlerts_.contains(id)) return;
    alerts.append(QVariantMap{{"id", id}, {"severity", severity}, {"text", text}});
  };
  const auto diag = audioIo_.engineSnapshot().diagnostics;
  quint64 stalls = 0;
  for (const auto& s : sources_) if (s) stalls += s->stalls.load();
  if (stalls > 0) push(QStringLiteral("decoder_starvation"), QStringLiteral("warn"), QStringLiteral("Audio decoder stalled (%1). Check storage speed.").arg(stalls));
  if (diag.clippingEvents > 0) push(QStringLiteral("clipping"), QStringLiteral("danger"), QStringLiteral("Master clipping detected (%1 events). Lower gain.").arg(diag.clippingEvents));
  if (recorder_.status().diskWarning) push(QStringLiteral("low_storage"), QStringLiteral("danger"), QStringLiteral("Low recording storage space."));
  if (diag.dspLoadPercent > 80.0 || audioIo_.callbackMisses.load() > 0) {
    push(QStringLiteral("cpu_overload"), QStringLiteral("warn"), QStringLiteral("High DSP load (%1%). Increase buffer or enable Safe Mode.").arg(diag.dspLoadPercent, 0, 'f', 0));
  }
  for (int i = 0; i < 4; ++i) {
    const auto d=deckSnapshot(i);
    if(d.decodeStatus==PlaybackAvailability::Failed) push(QStringLiteral("deck_decode_failed_%1").arg(i),QStringLiteral("danger"),QStringLiteral("Deck %1 stopped: audio could not be decoded. Press Play to retry or load another track.").arg(QChar('A'+i)));
    if (d.playing && d.frames() > 0 && !deckMeta_[i].smart.manualOverride && deckMeta_[i].smart.bpmConfidence < 0.72f) {
      push(QStringLiteral("uncertain_grid_%1").arg(i), QStringLiteral("info"),
           QStringLiteral("Deck %1 beat grid uncertain (%2%). Tap Sense to confirm.").arg(QChar('A' + i)).arg(int(deckMeta_[i].smart.bpmConfidence * 100)));
    }
  }
  return alerts;
}

void StudioBackend::dismissAlert(const QString& alertId) {
  if (alertId.isEmpty()) return;
  dismissedAlerts_.insert(alertId);
  emit changed();
}

QVariantMap StudioBackend::smartTransitionPlan(int fromDeck, int toDeck) {
  QVariantMap m;
  if (fromDeck < 0 || fromDeck >= 4 || toDeck < 0 || toDeck >= 4) return m;
  const auto& a=deckMeta_[fromDeck].smart;
  const auto& b=deckMeta_[toDeck].smart;
  m["gridConfidence"]=std::min(a.bpmConfidence,b.bpmConfidence);
  m["keyConfidence"]=std::min(a.keyConfidence,b.keyConfidence);
  m["gridWarning"]=a.isVariableTempo || b.isVariableTempo || std::min(a.bpmConfidence,b.bpmConfidence)<0.75;
  m["energyDelta"]=b.energy-a.energy;
  m["ready"]=deckSnapshot(fromDeck).frames()>0 && deckSnapshot(toDeck).frames()>0;
  for (auto id:{fromDeck,toDeck}) {
    const auto& meta=deckMeta_[id];
    if (meta.smart.manualOverride) continue;
    for (const auto& region:meta.profile.value("tempo").toList()) {
      if (std::abs(region.toMap()["bpm"].toDouble()-meta.smart.bpm)>4) m["gridWarning"]=true;
    }
  }
  const auto p = SmartEngine::planTransition(deckMeta_[fromDeck].smart, deckMeta_[toDeck].smart, 8);
  if (a.bpm>0 && !m["gridWarning"].toBool() && m["ready"].toBool()) {
    const auto& meta=deckMeta_[fromDeck];
    const double end=meta.profile.value("exit",deckSnapshot(fromDeck).frames()/48000.).toDouble();
    const double phrase=4*8*60/a.bpm;
    const int phrases=int(std::floor((end-p.durationSec-a.beatOffsetSec)/phrase));
    if (phrases>=0) m["suggestedExit"]=a.beatOffsetSec+phrases*phrase;
  }
  m[QStringLiteral("bars")] = p.bars;
  m[QStringLiteral("durationSec")] = p.durationSec;
  m[QStringLiteral("harmonic")] = p.harmonic;
  m[QStringLiteral("vocalCollision")] = p.vocalCollision;
  m[QStringLiteral("bassCollision")] = p.bassCollision;
  m[QStringLiteral("gainMatchDb")] = p.gainMatchDb;
  m[QStringLiteral("style")] = QString::fromStdString(p.style);
  m[QStringLiteral("eqAdvice")] = QString::fromStdString(p.eqAdvice);
  return m;
}

bool StudioBackend::startMultitrackRecording(const QString& dirPath, bool float32) {
  if (platformBackground_ || recorder_.active() || !ensurePlatformAudioForPlayback()) return false;
  const QString baseDir=dirPath.isEmpty() || PlatformAudioSession::isAndroidPlatform()
      ? recordingStorageDirectory() : dirPath;
  if (baseDir.isEmpty() || !QDir().mkpath(baseDir)) { emit problem("Recording folder unavailable"); return false; }
  sessionFolder_=baseDir;
  const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss_zzz"));
  const std::vector<RecorderStemSpec> stems = {
    {"master", QDir(baseDir).filePath(QStringLiteral("DjFila_%1_master.wav").arg(stamp)).toStdString()},
    {"music", QDir(baseDir).filePath(QStringLiteral("DjFila_%1_music.wav").arg(stamp)).toStdString()},
    {"mic", QDir(baseDir).filePath(QStringLiteral("DjFila_%1_mic.wav").arg(stamp)).toStdString()},
  };
  const bool ok = recorder_.start(audioIo_.engineSnapshot().diagnostics.sampleRate, float32 ? WavFormat::Float32 : WavFormat::Pcm16, stems);
  if (!ok) emit problem(QString::fromStdString(recorder_.status().lastError));
  emit changed();
  return ok;
}

void StudioBackend::stopMultitrackRecording() {
  recorder_.stop();
  emit changed();
}

QVariantMap StudioBackend::recorderStatus() const {
  const auto st = recorder_.status();
  QVariantMap m;
  m[QStringLiteral("active")] = st.active;
  m[QStringLiteral("float32")] = st.format == WavFormat::Float32;
  m[QStringLiteral("framesWritten")] = static_cast<qint64>(st.framesWritten);
  m[QStringLiteral("droppedFrames")] = static_cast<qint64>(st.droppedFrames);
  m[QStringLiteral("bytesWritten")] = static_cast<qint64>(st.bytesWritten);
  m["folder"]=sessionFolder_;
  m["queuedFrames"]=qulonglong(st.queuedFrames);
  m[QStringLiteral("diskWarning")] = st.diskWarning;
  m[QStringLiteral("lastError")] = QString::fromStdString(st.lastError);
  return m;
}

QVariantMap StudioBackend::diagnosticsMap() const {
  const auto d = audioIo_.engineSnapshot().diagnostics;
  QVariantMap m;
  m[QStringLiteral("sampleRate")] = d.sampleRate;
  m[QStringLiteral("bufferSize")] = static_cast<int>(d.bufferSize);
  m[QStringLiteral("estimatedLatencyMs")] = d.estimatedLatencyMs;
  m[QStringLiteral("lastProcessMs")] = d.lastProcessMs;
  m[QStringLiteral("peakProcessMs")] = d.peakProcessMs;
  quint64 stalls=0, errors=0;
  for (auto& src:sources_) if (src) { stalls+=src->stalls.load(); errors+=src->failures.load(); }
  m["callbackMisses"]=qulonglong(audioIo_.callbackMisses.load()+audioIo_.lateRefills.load());
  m["lateRefills"]=qulonglong(audioIo_.lateRefills.load());
  m["renderDeadlineMisses"]=qulonglong(audioIo_.callbackMisses.load());
  m["refillFrames"]=qulonglong(audioIo_.refillFrames.load());
  m["maxRefillGapMicros"]=qulonglong(audioIo_.maxRefillGapMicros.load());
  m["editConflicts"]=qulonglong(audioIo_.editConflicts.load());
  m["controlQueueRejected"]=qulonglong(audioIo_.rejectedControls());
  m["inputDrops"]=qulonglong(audioIo_.inputDrops.load());
  m["inputStarved"]=qulonglong(audioIo_.inputStarved.load());
  m["indexPaused"]=pauseIndex_.load();
  m["decoderStalls"]=stalls;
  m["decoderErrors"]=errors;
  m[QStringLiteral("dspLoadPercent")] = d.dspLoadPercent;
  quint64 outputUnderruns=sinkUnderruns_;
#ifdef Q_OS_WIN
  if(audioSink_) outputUnderruns+=audioSink_->underruns();
#endif
  m[QStringLiteral("underruns")] = static_cast<qint64>(d.underruns+outputUnderruns);
  m[QStringLiteral("sinkUnderruns")] = qulonglong(outputUnderruns);
#ifdef Q_OS_WIN
  m[QStringLiteral("outputBackend")]=QStringLiteral("WASAPI event worker");
#elif defined(Q_OS_ANDROID)
  m[QStringLiteral("outputBackend")]=QStringLiteral("Qt Android audio worker");
#else
  m[QStringLiteral("outputBackend")]=QStringLiteral("Qt audio");
#endif
  m[QStringLiteral("overruns")] = static_cast<qint64>(d.overruns);
  m[QStringLiteral("clippingEvents")] = static_cast<qint64>(d.clippingEvents);
  m[QStringLiteral("activePlugins")] = static_cast<int>(d.activePlugins);
  m[QStringLiteral("masterLufs")] = d.masterLufs;
  m[QStringLiteral("masterTruePeak")] = d.masterTruePeak;
  m[QStringLiteral("headroomDb")] = d.headroomDb;
  m[QStringLiteral("safeMode")] = d.safeMode;
  m[QStringLiteral("emergencyMicMute")] = d.emergencyMicMute;
  m[QStringLiteral("deviceConnected")] = outputActive() && d.deviceConnected;
  m[QStringLiteral("outputError")] = outputError_;
  m[QStringLiteral("outputState")] = audioSink_ ? int(audioSink_->state()) : int(QtAudio::StoppedState);
  m[QStringLiteral("outputSampleRate")] = audioSink_ ? audioSink_->format().sampleRate() : 0;
  m[QStringLiteral("outputSampleFormat")] = audioSink_ ? int(audioSink_->format().sampleFormat()) : 0;
  m[QStringLiteral("outputBufferBytes")] = audioSink_ ? audioSink_->bufferSize() : 0;
  m[QStringLiteral("outputBufferFrames")] = audioSink_ && audioSink_->format().bytesPerFrame()>0
      ? qlonglong(audioSink_->bufferSize()/audioSink_->format().bytesPerFrame()) : 0LL;
  m[QStringLiteral("outputBufferMs")] = audioSink_ && audioSink_->format().bytesPerFrame()>0 && audioSink_->format().sampleRate()>0
      ? 1000.0*audioSink_->bufferSize()/audioSink_->format().bytesPerFrame()/audioSink_->format().sampleRate() : 0.;
  return m;
}

QVariantMap StudioBackend::hardwareCapsMap() const {
  const auto& c = engine_.hardwareCapabilities();
  QVariantMap m;
  m[QStringLiteral("outputDevice")] = QString::fromStdString(c.outputDeviceName);
  m[QStringLiteral("inputDevice")] = QString::fromStdString(c.inputDeviceName);
  m[QStringLiteral("outputChannels")] = c.physicalOutputChannels;
  m[QStringLiteral("inputChannels")] = c.physicalInputChannels;
  m[QStringLiteral("outputActive")] = outputActive();
  m[QStringLiteral("outputError")] = outputError_;
  m[QStringLiteral("outputIndex")] = activeOutputIdx_;
  m[QStringLiteral("outputSampleRate")] = audioSink_ ? audioSink_->format().sampleRate() : 0;
  m[QStringLiteral("outputSampleFormat")] = audioSink_ ? int(audioSink_->format().sampleFormat()) : 0;
  m[QStringLiteral("outputBufferBytes")] = audioSink_ ? audioSink_->bufferSize() : 0;
  m[QStringLiteral("hasHeadphoneBus")] = outputActive() && audioIo_.hasIndependentCueRoute();
  m[QStringLiteral("headphoneRouteAvailable")] = c.supportsIndependentHeadphoneBus();
  m[QStringLiteral("splitCueRouted")] = outputActive() && audioIo_.hasSplitCueRoute();
  m[QStringLiteral("hasBoothBus")] = outputActive() && audioIo_.hasRoute(3);
  m[QStringLiteral("hasStageBus")] = outputActive() && audioIo_.hasRoute(4);
  QVariantList buses,levels;
  for (int i=0;i<4;++i) {
    buses.append(audioSink_ ? audioIo_.routeBus(i) : 0);
    levels.append(audioSink_ ? audioIo_.routeLevel(i) : 0.f);
  }
  m[QStringLiteral("routeBuses")] = buses;
  m[QStringLiteral("routeLevels")] = levels;
  return m;
}

} // namespace djfila



