#pragma once
#include "media.hpp"
#include "session_recovery.hpp"
#include <QElapsedTimer>
#include <QTimer>
#include "audio_output_adapter.hpp"
#include "phantom_link.hpp"
#include "vocal_advisor.hpp"
#include <QThreadPool>
#include <sqlite3.h>

#include "djfila/audio_engine.hpp"
#include "djfila/realtime_control.hpp"
#include "djfila/midi_controller.hpp"
#include "djfila/multitrack_recorder.hpp"
#include "djfila/smart_engine.hpp"
#include "djfila/soundboard.hpp"
#include "djfila/soundcheck.hpp"

#include <QAudioDevice>
#include <QAudioSink>
#include "threaded_audio_sink.hpp"
#ifdef Q_OS_WIN
#include "windows_audio_sink.hpp"
#endif
#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>
#include <QObject>
#include <QSet>
#include <QSettings>
#include <QStringList>
#include <QUdpSocket>
#include <QVariantList>
#include <QVariantMap>

#include <array>
#include <chrono>
#include <memory>
#include <mutex>

class DjFilaQtIntegrationTests;

namespace djfila {

// Pull-mode QIODevice bridging QAudioSink directly to authoritative djfila::AudioEngine.
class EngineAudioIoDevice final : public QIODevice {
  Q_OBJECT
public:
  EngineAudioIoDevice(AudioEngine* engine, SoundcheckEngine* soundcheck, MultitrackWavRecorder* recorder, SoundboardEngine* soundboard = nullptr, QObject* parent = nullptr);

  struct MicTelemetry {
    float input{0.0f};
    float output{0.0f};
    bool clipped{false};
    bool muted{false};
    float feedbackHz{0.0f};
  };
  MicTelemetry micTelemetry() const noexcept {
    return {
      micInPeak_.load(std::memory_order_relaxed),
      micOutPeak_.load(std::memory_order_relaxed),
      micClipped_.load(std::memory_order_relaxed),
      micMuted_.load(std::memory_order_relaxed),
      micFeedbackHz_.load(std::memory_order_relaxed)
    };
  }
  void setSoundboard(SoundboardEngine* sb) noexcept { soundboard_ = sb; }

  bool isSequential() const override { return true; }
  qint64 bytesAvailable() const override {
    return QIODevice::bytesAvailable()+qint64(transportFrames_ ? transportFrames_ : blockFrames_)*outputAdapter_.frameBytes();
  }
  void startStream(int frames=256,int channels=2,int sampleRate=48000,
                   DevicePcm sampleFormat=DevicePcm::Float32,int transportFrames=0);
  bool setPair(int pair,int bus,float level);
  int channels() const { return outputAdapter_.channels(); }
  int routeBus(int pair) const;
  float routeLevel(int pair) const;
  bool hasRoute(int bus) const;
  bool hasIndependentCueRoute() const;
  bool hasSplitCueRoute() const;
  // Only used during stopped-sink configuration. Live split-cue commands
  // update routing and DSP together on the render owner.
  void setSplitCueOutput(bool enabled) noexcept {
    controlPlane_.setSplitCueState(enabled);
    splitCueOutput_.store(enabled,std::memory_order_relaxed);
  }
  bool submitControl(const AudioControlCommand& cmd);
  void setRealtimeActive(bool active);
  RealtimeEngineSnapshot engineSnapshot() const noexcept;
  std::uint64_t rejectedControls() const noexcept { return controlPlane_.rejected(); }
  bool hasPendingControls() const noexcept { return controlPlane_.hasPending(); }
  // Producer must be stopped. Only the render owner (or exclusive cold edit) may move the consumer tail.
  void clearInput() { beginDeckChange();micInRing_.clear();endDeckChange(); }
  std::atomic_uint64_t callbackMisses{}, slowCallbacks{}, editConflicts{}, inputDrops{}, inputStarved{};
  std::atomic_uint64_t lateRefills{}, refillFrames{}, maxRefillGapMicros{};
  std::atomic_bool inputActive{};
  bool tryEdit() { return !processing_.test_and_set(); }
  void beginDeckChange() {
    while (processing_.test_and_set()) std::this_thread::yield();
    if(engine_) controlPlane_.drain(*engine_,RealtimeControlPlane::kCapacity);
  }
  void endDeckChange() {
    if(engine_) controlPlane_.publish(*engine_);
    processing_.clear();
  }
  // Sink worker calls only the render operation, not QIODevice internals.
  qint64 pullTransport(char* data, qint64 bytes) { return readData(data,bytes); }
  void stopStream();
  void pushLiveMicBlock(const float* samples, std::size_t n);

protected:
  qint64 readData(char* data, qint64 maxlen) override;
  qint64 writeData(const char* data, qint64 len) override;

private:
  void renderFloatFrames(float* data, std::size_t n) noexcept;
  AudioOutputAdapter outputAdapter_;
  std::atomic_bool splitCueOutput_{};
  AudioEngine* engine_{nullptr};
  SoundcheckEngine* soundcheck_{nullptr};
  MultitrackWavRecorder* recorder_{nullptr};
  SoundboardEngine* soundboard_{nullptr};
  std::vector<float> outL_, outR_, hpL_, hpR_, musL_, musR_, micL_, micR_, sbL_, sbR_;
  LockFreeSpsc<float, 16384> micInRing_;
  std::atomic_flag processing_{};
  RealtimeControlPlane controlPlane_;
  std::atomic_bool realtimeActive_{};
  mutable RealtimeEngineSnapshot uiSnapshot_{};
  int blockFrames_{256}, channels_{2}, transportFrames_{};
  static constexpr std::size_t kMaxTransportFrames=16384;
  std::chrono::steady_clock::time_point lastRefill_{};
  std::size_t lastRefillFrames_{};
  std::array<float,512> boothL_{},boothR_{},stageL_{},stageR_{};
  std::array<std::atomic<std::uint64_t>,4> routePair_{};
  std::atomic<float> micInPeak_{0.0f}, micOutPeak_{0.0f}, micFeedbackHz_{0.0f};
  std::atomic<bool> micClipped_{false}, micMuted_{false};
  std::vector<float> micScratch_;
};

// Single authoritative Qt 6.8 QObject backend for DjFila native desktop & mobile.
// Satisfies 100% of untouched ui/Main.qml + ui/components/Live.qml calls AND
// exposes Smart Engine, Concert Mode, Soundcheck, Stage View & Diagnostics.
class StudioBackend final : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool ghostMixEnabled READ ghostMixEnabled NOTIFY ghostMixChanged)
  Q_PROPERTY(QString ghostMixStatus READ ghostMixStatus NOTIFY ghostMixChanged)
  Q_PROPERTY(bool libraryScanning READ libraryScanning NOTIFY libraryScanChanged)
  Q_PROPERTY(QString libraryScanStatus READ libraryScanStatus NOTIFY libraryScanChanged)
  Q_PROPERTY(bool libraryHasRoots READ libraryHasRoots NOTIFY libraryScanChanged)
  Q_PROPERTY(bool concertMode READ concertMode WRITE setConcertMode NOTIFY modeChanged)
  Q_PROPERTY(bool stageView READ stageView WRITE setStageView NOTIFY modeChanged)
  Q_PROPERTY(bool controlsLocked READ controlsLocked WRITE setControlsLocked NOTIFY safetyChanged)
  Q_PROPERTY(bool safeMode READ safeMode WRITE setSafeMode NOTIFY safetyChanged)
  Q_PROPERTY(bool emergencyMicMute READ emergencyMicMute WRITE setEmergencyMicMute NOTIFY safetyChanged)

public:
  explicit StudioBackend(QObject* parent = nullptr);
  ~StudioBackend() override;

  // Authoritative engine access (used by tests & direct native integrations)
  AudioEngine& audioEngine() noexcept { return engine_; }
  SmartEngine& smartEngine() noexcept { return smart_; }
  SoundcheckEngine& soundcheckEngine() noexcept { return soundcheck_; }
  SoundboardEngine& soundboardEngine() noexcept { return soundboard_; }
  EngineAudioIoDevice& audioIo() noexcept { return audioIo_; }
  PhantomLinkService& phantomLink() noexcept { return link_; }
  MidiControllerManager& midiManager() noexcept { return midi_; }

  // Properties
  bool concertMode() const noexcept { return concertMode_; }
  void setConcertMode(bool on);
  bool stageView() const noexcept { return stageView_; }
  void setStageView(bool on);
  bool controlsLocked() const noexcept { return controlsLocked_; }
  void setControlsLocked(bool on);
  bool safeMode() const noexcept { return engine_.safeModeEnabled(); }
  void setSafeMode(bool on);
  bool emergencyMicMute() const noexcept { return engine_.emergencyMicMuted(); }
  void setEmergencyMicMute(bool on);

  // ---- Build-106 Main.qml & Live.qml Q_INVOKABLE API ----
  Q_INVOKABLE QVariant screenValue(const QString& key, const QVariant& fallback = QVariant()) const;
  Q_INVOKABLE void setScreenValue(const QString& key, const QVariant& value);
  Q_INVOKABLE bool automix() const { return automix_; }
  Q_INVOKABLE void setAutomix(bool on);
  Q_INVOKABLE bool startDeckTransition();
  Q_INVOKABLE bool startPlaylistMix(const QVariantList& rows);
  Q_INVOKABLE QString automixStatus() const { return mixStatus_; }
  bool ghostMixEnabled() const noexcept { return ghostEnabled_; }
  QString ghostMixStatus() const { return ghostStatus_; }
  Q_INVOKABLE bool setGhostMix(bool enabled);
  Q_INVOKABLE bool splitCue() const { return splitCue_; }
  Q_INVOKABLE void setSplitCue(bool on);
  Q_INVOKABLE double cueMix() const { return cueMix_; }
  Q_INVOKABLE void setCueMix(double v);
  Q_INVOKABLE int curve() const { return curveIdx_; }
  Q_INVOKABLE void setCurve(int idx);
  Q_INVOKABLE QVariantList performanceHistory() const;
  Q_INVOKABLE QVariantList smartPlaylists() const;
  Q_INVOKABLE bool saveSmartPlaylist(const QString& name,const QVariantMap& filters);
  Q_INVOKABLE void updateTrack(const QString& path,const QString& field,const QVariant& value);
  Q_INVOKABLE bool relinkTrack(const QString& oldPath,const QUrl& replacement);
  Q_INVOKABLE void scanFolder(const QUrl&);
  Q_INVOKABLE void discoverMusic();
  Q_INVOKABLE void rescanMusic();
  Q_INVOKABLE void cancelLibraryScan();
  Q_INVOKABLE QUrl musicFolder() const;
  bool libraryScanning() const { return libraryScanning_; }
  QString libraryScanStatus() const { return libraryScanStatus_; }
  bool libraryHasRoots() const;
  Q_INVOKABLE QVariantList libraryEntries() const;
  Q_INVOKABLE void toggleFavorite(const QString& path);
  Q_INVOKABLE bool openTrack(int deckIdx, const QString& path);
  Q_INVOKABLE bool load(int deckIdx, const QUrl& url);
  Q_INVOKABLE bool loadDemoTracks();
  Q_INVOKABLE QStringList devices() const;
  Q_INVOKABLE QStringList inputDevices() const;
  Q_INVOKABLE void configure(int deviceIndex, int bufferSize);
  Q_INVOKABLE QVariantList channelOptions(int deviceIndex) const;
  Q_INVOKABLE bool configureOutputs(int deviceIndex,int frames,int channels);
  Q_INVOKABLE bool mapOutput(int pair,int bus,double level,bool confirmed);
  Q_INVOKABLE bool micConnected() const { return micSourceIo_!=nullptr; }
  Q_INVOKABLE QString info() const;
  Q_INVOKABLE QString version() const { return QStringLiteral("0.7.0"); }
  Q_INVOKABLE QString buildIdentity() const;
  Q_INVOKABLE int buildNumber() const;
  Q_INVOKABLE void updates(bool silent);
  Q_INVOKABLE bool recording() const { return recorder_.status().active; }
  Q_INVOKABLE void record();
  Q_INVOKABLE double limiterGr() const { return audioIo_.engineSnapshot().diagnostics.limiterGainReduction; }
  Q_INVOKABLE bool clipped() const { return audioIo_.engineSnapshot().diagnostics.clippingEvents > 0; }
  Q_INVOKABLE void setKeepAwake(bool on);
  Q_INVOKABLE QVariantMap androidInsets() const;
  Q_INVOKABLE void setPlatformPickerActive(bool active);
  Q_INVOKABLE void action(int deckIdx, int op);
  Q_INVOKABLE quint32 transportCue(int deckIdx,bool pressed,quint32 gesture=0);
  Q_INVOKABLE double value(int channelKey) const;
  Q_INVOKABLE QVariantMap state(int deckIdx) const;
  Q_INVOKABLE QVariantMap deckTransportState(int deckIdx) const;
  Q_INVOKABLE QVariantMap deckMediaMeta(int deckIdx) const;
  Q_INVOKABLE void perform(const QVariantMap& cmd);
  Q_INVOKABLE QVariantMap linkState() const;
  Q_INVOKABLE QVariantMap linkPairingInfo() const;
  Q_INVOKABLE QVariantList linkDiscoveredHosts() const;
  Q_INVOKABLE QVariantList linkConnectedControllers() const;
  Q_INVOKABLE QVariantList linkTrustedDevices() const;
  Q_INVOKABLE QVariantList linkPendingApprovals() const;
  Q_INVOKABLE QVariantMap linkLatencyMetrics() const;
  Q_INVOKABLE QVariantMap linkRemoteState() const;
  Q_INVOKABLE QVariantList linkRemoteLibrary() const;
  Q_INVOKABLE void linkStartHost(int mode, const QString& sessionName = QString(), int port = 0, bool requireApproval = false);
  Q_INVOKABLE void linkStopSession();
  Q_INVOKABLE void linkRefreshPin();
  Q_INVOKABLE void linkSetRequireApproval(bool require);
  Q_INVOKABLE void linkApprovePending(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer);
  Q_INVOKABLE void linkRejectPending(const QString& deviceId);
  Q_INVOKABLE void linkAssignController(const QString& deviceId, int deckMask, bool allowMixer, bool allowLibrary, bool allowTransfer);
  Q_INVOKABLE void linkDisconnectController(const QString& deviceId);
  Q_INVOKABLE void linkRevokeDevice(const QString& deviceId);
  Q_INVOKABLE void linkRestoreDevice(const QString& deviceId);
  Q_INVOKABLE void linkStartDiscovery();
  Q_INVOKABLE void linkStopDiscovery();
  Q_INVOKABLE void linkConnectManual(const QString& ip, int port, const QString& pin,
                                     const QString& expectedFp = QString(), int mode = 1);
  Q_INVOKABLE void linkConnectQr(const QString& qrUri, int mode = 1);
  Q_INVOKABLE void linkReconnect();
  Q_INVOKABLE void linkSendJog(int deckIdx, bool touching, double velocity, double bend = 0.0);
  Q_INVOKABLE void linkBrowseRemoteLibrary(const QString& query = QString(), int offset = 0, int limit = 50);
  Q_INVOKABLE void linkLoadRemoteTrack(int deckIdx, const QString& canonicalPath);
  Q_INVOKABLE void linkRequestTrackTransfer(const QString& canonicalPath, const QString& saveDir = QString());

  // ---- Phase 7 Native Concert Mode, Mic Mixer & Plugin Rack API ----
  Q_INVOKABLE bool enableMicrophone(bool on, int inputDeviceIndex = -1, bool confirmed = false);
  Q_INVOKABLE void setMicGain(int ch, double gain01);
  Q_INVOKABLE void setMicMute(int ch, bool muted);
  Q_INVOKABLE void setMicMonitor(int ch, bool enabled);
  Q_INVOKABLE void setMicEq(int ch, double hpfHz, double lowDb, double midDb, double highDb);
  Q_INVOKABLE QStringList micPresets() const;
  Q_INVOKABLE void applyMicPreset(int ch, const QString& presetName);
  Q_INVOKABLE QVariantList builtInPlugins() const;
  Q_INVOKABLE QVariantList pluginControls(int ch,int slot);
  Q_INVOKABLE bool editPlugin(int ch,int slot,const QString& key,double value);
  Q_INVOKABLE QVariantMap micMeters();
  Q_INVOKABLE QVariantList micRackSlots(int ch) const;
  Q_INVOKABLE bool micAddPlugin(int ch, const QString& pluginId);
  Q_INVOKABLE bool micMovePlugin(int ch, int fromIdx, int toIdx);
  Q_INVOKABLE bool micRemovePlugin(int ch, int idx);
  Q_INVOKABLE void micSetPluginBypass(int ch, int idx, bool bypassed);
  Q_INVOKABLE void setTalkover(bool enabled, double sensDb, double depthDb, double attMs, double relMs, bool freqSel, bool overrideOn);
  Q_INVOKABLE void triggerSampler(int padIdx);
  Q_INVOKABLE void setSoundboardVolume(double vol01);
  Q_INVOKABLE double soundboardVolume() const { return soundboard_.volume(); }
  Q_INVOKABLE void stopAllSamples();
  Q_INVOKABLE QStringList concertScenes() const;
  Q_INVOKABLE bool saveConcertScene(const QString& name);
  Q_INVOKABLE bool recallConcertScene(const QString& name);
  Q_INVOKABLE bool deleteConcertScene(const QString& name);

  // ---- Phase 7 Soundcheck, Smart Engine, Multitrack Recording & Diagnostics ----
  Q_INVOKABLE void soundcheckActivateTone(int target, double freqHz = 1000.0, double levelDb = -24.0);
  Q_INVOKABLE void soundcheckStopTone();
  Q_INVOKABLE QVariantMap soundcheckStatus();
  Q_INVOKABLE bool soundcheckSaveVenue(const QString& venueName);

  Q_INVOKABLE int smartMode() const { return static_cast<int>(smart_.mode()); }
  Q_INVOKABLE void setSmartMode(int modeIdx);
  Q_INVOKABLE QVariantList smartRecommendations(int deckIdx);
  Q_INVOKABLE void dismissRecommendation(const QString& path);
  Q_INVOKABLE void clearDismissedRecommendations();
  Q_INVOKABLE QVariantMap analysisProfile(int id) const;
  Q_INVOKABLE bool correctGrid(int id, double bpm, double offsetMs);
  Q_INVOKABLE bool halfBpm(int id);
  Q_INVOKABLE bool doubleBpm(int id);
  Q_INVOKABLE bool setDownbeatHere(int id);
  Q_INVOKABLE bool nudgeGrid(int id, double deltaMs);
  Q_INVOKABLE QVariantMap deckSyncState(int deckIdx) const;
  Q_INVOKABLE bool startTransitionPreview(int fromDeck, int toDeck);
  Q_INVOKABLE void stopTransitionPreview();
  Q_INVOKABLE int transitionPreviewDeck() const { return previewDeck_; }
  Q_INVOKABLE QVariantList actionableAlerts() const;
  Q_INVOKABLE void dismissAlert(const QString& alertId);
  Q_INVOKABLE QVariantMap smartTransitionPlan(int fromDeck, int toDeck);

  Q_INVOKABLE bool startMultitrackRecording(const QString& dirPath, bool float32);
  Q_INVOKABLE void stopMultitrackRecording();
  Q_INVOKABLE QVariantMap recorderStatus() const;
  Q_INVOKABLE void exportRecording(const QUrl& file,bool normalize);
  Q_INVOKABLE QStringList privateRecordings() const;
  Q_INVOKABLE void exportPrivateRecording(const QString& path,bool normalize);
  Q_INVOKABLE void preparePrivateRecordingExport(const QString& path);
  Q_INVOKABLE void savePreparedRecording(const QString& path,const QUrl& destination);
  Q_INVOKABLE QVariantMap diagnosticsMap() const;
  // Explicit, offline recovery. The main entry point owns the private store.
  void attachRecovery(SessionRecovery* recovery);
  Q_INVOKABLE QVariantMap recoveryInfo() const;
  Q_INVOKABLE bool restoreRecovery();
  Q_INVOKABLE void cancelRecoveryRestore();
  Q_INVOKABLE bool discardRecovery();
  Q_INVOKABLE bool copyRecoveryReport();
  Q_INVOKABLE QVariantMap hardwareCapsMap() const;

  // ---- Native MIDI Controller & MIDI Learn API ----
  Q_INVOKABLE QVariantMap midiStatus() const;
  Q_INVOKABLE void refreshMidiDevices();
  Q_INVOKABLE bool connectMidiInput(int deviceId);
  Q_INVOKABLE bool connectMidiOutput(int deviceId);
  Q_INVOKABLE void disconnectMidi();
  Q_INVOKABLE void startMidiLearn(const QString& target, const QString& type = QStringLiteral("knob"));
  Q_INVOKABLE void cancelMidiLearn();
  Q_INVOKABLE QVariantList midiMappings() const;
  Q_INVOKABLE bool removeMidiMapping(const QString& midiKey);
  Q_INVOKABLE void clearMidiMappings();
  Q_INVOKABLE QString exportMidiProfile() const;
  Q_INVOKABLE int importMidiProfile(const QString& json);
  Q_INVOKABLE bool saveMidiProfileFile(const QUrl& url) const;
  Q_INVOKABLE int loadMidiProfileFile(const QUrl& url);
  Q_INVOKABLE bool sendMidiLed(const QString& target, bool active);
  Q_INVOKABLE QVariantList midiMonitorLog() const;
  Q_INVOKABLE void clearMidiMonitor();
  Q_INVOKABLE void injectMidiMessage(int status, int data1, int data2, const QString& deviceName = QStringLiteral("virtual"));

signals:
  void problem(const QString& message);
  void recoveryChanged();
  void changed();
  void loaded(int deck);
  void catalogChanged();
  void libraryScanChanged();
  void ghostMixChanged();
  void analysisReady(int deck);
  void exportResult(const QString& message);
  void recordingExportReady(const QString& privatePath);
  void modeChanged();
  void safetyChanged();
  void concertUpdated();
  void linkUpdated();
  void linkRemoteLibraryUpdated();
  void midiUpdated();
  void linkTransferDone(const QString& path, const QString& sha256, bool ok, const QString& error);

private:
  void initMidi();
  void maybeAutoConnectKnownMidi();
  void releaseMidiJogs();
  void handleMidiControl(const MidiControlEvent& ev);
  QString midiProfilePath() const;
  void refreshAudioDevices();
  int defaultOutputIndex() const;
  void stopOutput(const QString& reason);
  bool outputActive() const;
  void interruptPlatformAudio(const QString& reason);
  void prepareForRemoteControl();
  bool ensurePlatformAudioForPlayback();
  void beginBackgroundDeckPlayback();
  void rebuildWaveSummary(int deckIdx);
  QString deckTempoState(int deckIdx,std::size_t frames) const;
  QVariantMap buildLinkSnapshot() const;
  QVariantMap buildLinkDelta() const;

  struct DeckMeta {
    QString name;
    QString path;
    QString key;
    QString waveSummary, smallWave, cover;
    size_t waveFrameCount{}; // static coordinate of authoritative summary
    QVariantMap profile;
    std::array<double, 8> cues{-1, -1, -1, -1, -1, -1, -1, -1};
    SmartAnalysisResult smart;
    bool overviewPending{},overviewDone{};
    unsigned overviewGeneration{};
    bool tempoRefinementPending{},tempoRefinementDone{};
    unsigned tempoRefinementCursor{};
    unsigned tempoGeneration{};
    quint64 mediaRevision{};
  };

  AudioEngine engine_;
  SmartEngine smart_;
  SoundcheckEngine soundcheck_;
  SoundboardEngine soundboard_;
  MultitrackWavRecorder recorder_;
  EngineAudioIoDevice audioIo_;

  QMediaDevices mediaDevices_;
#ifdef Q_OS_ANDROID
  using StudioAudioSink=ThreadedAudioSink;
#elif defined(Q_OS_WIN)
  using StudioAudioSink=WindowsAudioSink;
#else
  using StudioAudioSink=QAudioSink;
#endif
  std::unique_ptr<StudioAudioSink> audioSink_;
  std::unique_ptr<QAudioSource> audioSource_;
  QIODevice* micSourceIo_{nullptr};
  PhantomLinkService link_;
  // Remote control remains selected until an explicit stop or start-host action.
  bool linkClientRequested_{false};
  MidiControllerManager midi_;
  bool midiAutoSuppressed_{false};
  bool midiAutoAttempted_{false};
  std::array<std::uint64_t,4> midiJogGeneration_{};
  std::array<bool,4> midiJogActive_{};
  // Native VCI-300/SX3 top-touch gesture and rim nudge are separate from Learn's
  // generic timed relative jog. Timers are owned by the Qt backend.
  std::array<QTimer*,4> midiVciScratchIdle_{}, midiVciBendTimer_{};
  std::array<std::array<bool,2>,4> midiVciBendHeld_{};
  std::array<quint32,4> midiVciCueTokens_{};
  void tickMidiVciBend(int deck);
  std::array<quint32,4> midiVciScratchEpoch_{}, midiVciNudgeEpoch_{};
  std::array<bool,4> midiVciScratchActive_{}, midiVciNudgeActive_{};
  bool midiVciLocalAllowed() const;
  void releaseMidiVciDeck(int deck);
#ifdef Q_OS_ANDROID
  QVariantMap midiAndroidState_;
#endif
  QSettings settings_;

  std::array<DeckMeta, 4> deckMeta_{};
  std::array<double, 24> mixerValues_{};
  QList<QAudioDevice> outputList_;
  QList<QAudioDevice> inputList_;
  QVariantList library_;
  std::atomic_uint libraryScanGeneration_{};
  bool libraryScanning_{false};
  QString libraryScanStatus_;
  QTimer* libraryPermissionTimer_{nullptr};
  void startLibraryScan(const QStringList& roots, bool android);
  bool openTrackInternal(int id,const QString& file,bool explicitImport);
  void applyLibraryScanBatch(unsigned generation,const QVariantList& batch);
  void finishLibraryScan(unsigned generation,const QStringList& roots,bool android,
                         const QSet<QString>& seen,const QString& error);

  sqlite3* catalog_{};
  bool saveEntry(const QVariantMap&);
  std::array<bool,4> reportedDecodeFailure_{};
  std::uint64_t pendingControlRecovery_{};
  QTimer* tempoChangedTimer_{}; // GUI-thread trailing notification, never delays audio commands.
  void saveCues(int,const RealtimeDeckSnapshot* stateOverride=nullptr);
  void maybeScheduleOverview(int id);
  void maybeScheduleTempoRefinement(int id);
  bool submitControl(const AudioControlCommand& cmd);
  bool submitManualControl(const AudioControlCommand& cmd);
  void releaseTransportCues();
  std::array<quint32,4> cuePressToken_{};
  quint32 nextCuePressToken_{0};
  std::array<std::uint32_t,4> cuePressEpoch_{};
  RealtimeDeckSnapshot deckSnapshot(int id) const { return audioIo_.engineSnapshot().decks[std::size_t(id)]; }
  QThreadPool pool_, indexer_;
  std::atomic_bool pauseIndex_{};
  quint64 lastPressure_{}, sinkUnderruns_{};
  int cooldownTicks_{};
  // Used by the control thread and background import/index jobs to discard superseded requests.
  std::array<std::atomic_uint,4> generation_{};
  // A current in-flight load must not be replaced by Ghost Mix.
  std::array<unsigned,4> openTrackPendingGeneration_{};
  friend class ::DjFilaQtIntegrationTests;
  std::array<std::shared_ptr<Media>,4> sources_;

  SessionRecovery* recovery_{nullptr};
  bool recoveryRestoring_{}, recoveryOpening_{}, recoveryFailed_{};
  QString recoveryStatus_;
  QString recoveryAnrSummary_;
  bool recoveryAnrPending_{};
  QElapsedTimer recoveryClock_, recoveryCheckpointClock_;
  std::array<unsigned,4> recoveryGeneration_{};
  std::array<bool,4> recoveryWaiting_{}, recoveryApplied_{};
  std::array<double,4> recoveryTargets_{};
  int recoveryLastTempoDeck_{-1};
  double recoveryLastTempoRate_{1.0};
  QVariantList recoveryDecks() const;
  QVariantMap recoveryDiagnostics() const;
  void checkpointRecovery();
  void pollRecovery();
  void recoveryLoaded(int id,unsigned generation,bool ok);

  QStringList mixQueue_;
  QString mixStatus_;
  int mixDeck_{-1}, mixLoading_{-1};
  double mixStartFrame_{-1}, mixNextFrame_{};
  bool mixInternalLoad_{};
  bool oneShotTransition_{}, transitionSettlePending_{};
  std::uint64_t transitionSerialExpected_{};
  void tickAutomix();
  void endAutomix(const QString& reason);
  bool ghostContextSafe() const;
  bool ghostTransportSafe(const RealtimeEngineSnapshot&,int from) const;
  bool ghostTrackPending(int id) const;
  bool ghostFromUnchanged() const;
  bool ghostCompatible(int from,int to,const RealtimeEngineSnapshot&) const;
  bool ghostMayInstallTrack(int id,unsigned generation) const;
  void ghostTrackLoaded(int id,unsigned generation,bool ok);
  void ghostManualActivity();
  void stopGhostMix(const QString& reason);
  void setGhostStatus(const QString& status);
  void tickGhostMix();
  void chooseGhostTrack(int from,int to,const RealtimeEngineSnapshot&);
  // Deliberately process-local, never saved or restored.
  bool ghostEnabled_{},ghostChoosing_{},ghostInternalLoad_{},ghostTransition_{};
  int ghostFrom_{-1},ghostLoadDeck_{-1};
  unsigned ghostFromGeneration_{},ghostLoadGeneration_{};
  quint64 ghostToken_{};
  QString ghostStatus_{QStringLiteral("Ghost Mix off")},ghostFromPath_,ghostTargetPath_;
  std::array<QString,2> ghostRetiredPath_{};
  std::array<unsigned,2> ghostRetiredGeneration_{};
  QSet<QString> ghostPlayed_;
  QElapsedTimer ghostQuietClock_;
  bool concertMode_{false};
  bool stageView_{false};
  bool controlsLocked_{false};
  bool automix_{false};
  bool splitCue_{false};
  double cueMix_{0.25};
  int curveIdx_{1};
  int activeOutputIdx_{0};
  QByteArray outputId_,inputId_;
  QString sessionFolder_;
  VocalAdvisor vocal_;
  int activeBufferSize_{256};
  QString outputError_;
  bool platformAudioInterrupted_{false};
  QByteArray interruptedOutputId_;
  int interruptedChannels_{2};
  bool platformPickerActive_{false};
  bool platformBackground_{false};
  bool backgroundPlaybackRequested_{false};
  int backgroundIdleTicks_{0};
  bool micPermissionPending_{false};

  // Phantom Sense private headphone preview & alert/recommendation state
  int previewDeck_{-1};
  bool previewPrevPlaying_{false};
  bool previewPrevPfl_{false};
  double previewPrevPlayhead_{0.0};
  QSet<QString> dismissedRecs_;
  QSet<QString> dismissedAlerts_;
};

} // namespace djfila



