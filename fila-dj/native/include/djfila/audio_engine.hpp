#pragma once

#include "djfila/dsp_primitives.hpp"
#include "djfila/plugin_rack.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace djfila {

enum class AudioBackendType {
  OfflineTest,
  WASAPI,
  ASIO,
  CoreAudio,
  PipeWire,
  ALSA,
  Oboe,
  AAudio
};

enum class PerformanceProfile {
  UltraLowLatency,
  Balanced,
  HighQuality,
  MobileBatterySaver,
  ConcertStability
};

enum class CrossfaderCurve { Linear, Smooth, Sharp };

enum class RecordingSource { Master, MusicOnly, MicOnly, ConcertSession };

struct HardwareCapabilities {
  AudioBackendType backend{AudioBackendType::OfflineTest};
  std::string outputDeviceName{"Default Stereo Output"};
  std::string inputDeviceName{"Default Microphone Input"};
  int physicalOutputChannels{2};
  int physicalInputChannels{1};
  std::vector<double> supportedSampleRates{44100.0, 48000.0, 96000.0};
  bool supportsIndependentHeadphoneBus() const noexcept { return physicalOutputChannels >= 4; }
  bool supportsIndependentBoothBus() const noexcept { return physicalOutputChannels >= 6; }
  bool supportsStageMonitorBus() const noexcept { return physicalOutputChannels >= 8; }
};

enum class PlaybackAvailability { Ready, Buffering, EndOfStream, Failed };

struct PlaybackSource {
  virtual ~PlaybackSource() = default;
  virtual std::size_t frames() const noexcept = 0;
  virtual bool sample(std::size_t frame, float fraction, float& left, float& right) noexcept = 0;
  virtual PlaybackAvailability availability(std::size_t) const noexcept { return PlaybackAvailability::Buffering; }
  // Optional render-safe, non-requesting seek admission. Default for simple
  // in-memory/test sources checks their reported frame availability.
  virtual bool cachedForSeek(std::size_t frame) noexcept {
    return availability(frame)==PlaybackAvailability::Ready &&
           availability(frame+1)==PlaybackAvailability::Ready;
  }
  virtual void retry() noexcept {}
};

// Deck-only fixed 250 ms delay. Allocated at engine prepare; history
// is invalidated in constant time on transport/safety discontinuities.
class DeckEcho {
public:
  void prepare(double sampleRate) {
    const double sr=std::clamp(sampleRate,8000.,192000.);
    const auto size=std::size_t(std::llround(sr*.25));
    left_.assign(size,0.f);right_.assign(size,0.f);
    rampStep_=float(1./(sr*.012));reset();
  }
  void reset() noexcept { position_=valid_=0;wet_=target_=0.f; }
  void setTarget(float amount) noexcept {
    const float target=std::isfinite(amount)?std::clamp(amount,0.f,1.f):0.f;
    // Off is a state boundary even if off/on arrive in one drain. A new
    // positive amount never revives the old delay while its short fade ends.
    if(target>0.f && target_==0.f)reset();
    target_=target;
  }
  bool active() const noexcept {return target_>0.f || wet_>0.f;}
  void process(float amount,float& l,float& r) noexcept {
    setTarget(amount);
    if(!active()||left_.empty()){reset();return;}
    wet_+=std::clamp(target_-wet_,-rampStep_,rampStep_);
    if(target_==0.f && wet_<=0.f){reset();return;} // exact steady bypass
    const float dl=valid_==left_.size()?left_[position_]:0.f;
    const float dr=valid_==right_.size()?right_[position_]:0.f;
    const float feedback=.35f*wet_;
    const float il=std::isfinite(l)?l:0.f,ir=std::isfinite(r)?r:0.f;
    left_[position_]=std::clamp(il+feedback*dl,-4.f,4.f);
    right_[position_]=std::clamp(ir+feedback*dr,-4.f,4.f);
    if(++position_==left_.size())position_=0;
    if(valid_<left_.size())++valid_;
    l=il+.65f*wet_*dl;r=ir+.65f*wet_*dr;
  }
private:
  std::vector<float> left_,right_;
  std::size_t position_{},valid_{};
  float wet_{},target_{},rampStep_{1.f};
};

// Independent render-owned beat delay, bounded to two output seconds.
class BeatPadEcho {
public:
  static std::size_t framesFor(int slot,double bpm,double rate,double sampleRate) noexcept {
    if(slot<0||slot>4||!std::isfinite(bpm)||!std::isfinite(rate)||!std::isfinite(sampleRate)||
       bpm<40.||bpm>260.||rate<.5||rate>2.)return 0;
    // Media is 48 kHz source frames; rate advances source frames per output frame.
    const double sr=std::clamp(sampleRate,8000.,192000.);
    const double beats=slot==0?.5:(slot==1?1.:(slot==2?.75:4.));
    const auto frames=std::size_t(std::llround(48000.*60./(bpm*rate)*beats));
    const auto bound=std::size_t(std::llround(sr*(slot<3?2.:16.)));
    return frames>0&&frames<=bound?frames:0;
  }
  void prepare(double sampleRate) {
    sampleRate_=std::clamp(sampleRate,8000.,192000.);
    const auto cap=std::size_t(std::llround(sampleRate_*2.));
    left_.assign(cap,0.f);right_.assign(cap,0.f);
    rampStep_=float(1./(sampleRate_*.012));
    // One-pole coefficients are calculated outside render, then interpolated
    // over four beats. Sweep LP 12 kHz -> 400 Hz, HP 30 Hz -> 3.2 kHz.
    auto a=[&](double hz){return float(1.-std::exp(-6.283185307179586*std::min(hz,sampleRate_*.45)/sampleRate_));};
    dubAlpha_=a(1800.);lpStart_=a(12000.);lpEnd_=a(400.);hpStart_=a(30.);hpEnd_=a(3200.);
    reset();
  }
  void reset() noexcept { pos_=valid_=delay_=pendingFrames_=0;wet_=0.f;slot_=mode_=pendingSlot_=-1;filterL_=filterR_=0.f; }
  bool start(int slot,float bpm,float rate) noexcept {
    const auto frames=framesFor(slot,bpm,rate,sampleRate_);
    if(!frames||(slot<3&&frames>left_.size()))return false;
    // Latest valid request wins. Repeating the current active slot is
    // idempotent, including reversing a pending switch without losing history.
    if(slot_==slot&&delay_==frames){pendingSlot_=-1;pendingFrames_=0;return true;}
    if(pendingSlot_==slot&&pendingFrames_==frames)return true;
    if(wet_<=0.f){install(slot,frames);return true;}
    pendingSlot_=slot;pendingFrames_=frames;return true;
  }
  void off() noexcept { slot_=-1;pendingSlot_=-1;pendingFrames_=0;if(wet_<=0.f)reset(); }
  int slot() const noexcept{return slot_;}
  int pendingSlot() const noexcept{return pendingSlot_;}
  bool active() const noexcept{return slot_>=0||wet_>0.f||pendingSlot_>=0;}
  void process(float& l,float& r) noexcept {
    if(!active()||!delay_){reset();return;}
    const bool fadeIn=slot_>=0&&pendingSlot_<0;
    wet_+=std::clamp((fadeIn?1.f:0.f)-wet_,-rampStep_,rampStep_);
    if(!fadeIn&&wet_<=0.f){
      // At exact dry, invalidate old history then begin a fresh 12 ms fade-in
      // on the next sample. No two-pad DSP, allocation or stale tail.
      const int next=pendingSlot_;const auto frames=pendingFrames_;
      if(next>=0)install(next,frames);else reset();
      return;
    }
    const float il=std::isfinite(l)?l:0.f,ir=std::isfinite(r)?r:0.f;
    if(mode_>=3) {
      // Hold the endpoint until Off; blend the overlay back to exact dry.
      const float phase=float(pos_)/float(delay_);
      const float a=mode_==3?std::lerp(lpStart_,lpEnd_,phase):std::lerp(hpStart_,hpEnd_,phase);
      filterL_+=a*(il-filterL_);filterR_+=a*(ir-filterR_);
      const float fl=mode_==3?filterL_:il-filterL_,fr=mode_==3?filterR_:ir-filterR_;
      l=std::lerp(il,fl,wet_);r=std::lerp(ir,fr,wet_);
      if(fadeIn&&pos_<delay_)++pos_;
      return;
    }
    float dl=valid_==delay_?left_[pos_]:0.f;
    float dr=valid_==delay_?right_[pos_]:0.f;
    if(mode_==2) {
      // Distinct dub repeat: low-pass the delayed signal and feedback.
      filterL_+=dubAlpha_*(dl-filterL_);filterR_+=dubAlpha_*(dr-filterR_);
      dl=filterL_;dr=filterR_;
    }
    const float feedback=mode_==2?.4f:.3f;
    left_[pos_]=std::clamp(il+wet_*feedback*dl,-4.f,4.f);
    right_[pos_]=std::clamp(ir+wet_*feedback*dr,-4.f,4.f);
    if(++pos_==delay_)pos_=0;
    if(valid_<delay_)++valid_;
    l=il+.45f*wet_*dl;r=ir+.45f*wet_*dr;
  }
private:
  std::vector<float> left_,right_;
  void install(int slot,std::size_t frames) noexcept {reset();delay_=frames;slot_=mode_=slot;}
  std::size_t pos_{},valid_{},delay_{},pendingFrames_{};
  double sampleRate_{48000.};
  float wet_{},rampStep_{1.f},filterL_{},filterR_{};
  float dubAlpha_{},lpStart_{},lpEnd_{},hpStart_{},hpEnd_{};
  int slot_{-1},mode_{-1},pendingSlot_{-1};
};

struct DeckState {
  PlaybackSource* stream{};
  std::atomic<PlaybackAvailability> decodeStatus{PlaybackAvailability::Ready};
  std::size_t starvedFrames{}; // audio-thread owned; reset on track replacement
  std::size_t frames() const noexcept { return stream ? stream->frames() : audioL.size(); }
  std::vector<float> audioL;
  std::vector<float> audioR;
  double playhead{0.0};
  double slipHead{0.0};
  bool playing{false};
  bool reverse{false};
  bool slipMode{false};
  bool keyLock{false};
  bool pfl{false};
  bool cuePreviewOnly{false};
  // Independent transport cue, owned by the render thread (not Hot Cue 1).
  double transportCueFrame{0.0};
  std::uint32_t transportCueEpoch{0};
  // Render-owned discontinuity revision and one-shot Back2b state.
  std::uint32_t transportRevision{},backJumpSerial{};
  bool backJumpPending{};
  double backJumpDistance{};
  float backJumpGain{1.f};
  int backJumpResult{}; // 0 idle, 1 pending, 2 done, 3 canceled, 4 refused
  void cancelBackJump() noexcept {if(backJumpPending){backJumpPending=false;backJumpResult=3;}}

  bool transportCueDown{false}, transportCueHeld{false};
  bool isolatorMode{false};
  bool loopEnabled{false};
  double loopStart{0.0};
  double loopEnd{0.0};
  float bpm{120.0f};
  // Vinyl Half Spd is an independent render-owned factor; the user's
  // tempo remains authoritative and no saved tempo is ever restored.
  float halfFactor{1.f};
  bool halfTarget{};
  int halfExitPad{-1};
  bool halfSpeedBusy() const noexcept {return halfTarget || halfFactor<1.f;}
  float effectiveRate() const noexcept {return rate*halfFactor;}
  void clearHalfSpeed() noexcept {halfTarget=false;halfFactor=1.f;halfExitPad=-1;}
  float rate{1.0f};
  float scratchVelocity{0.0f};
  bool scratching{false};
  // Physical controller scratch ownership and transient, render-owned nudge.
  // A nudge never overwrites the persistent tempo or Sync/BPM state.
  bool controllerScratching{};
  float controllerNudge{};
  std::size_t controllerNudgeRemaining{};
  std::size_t controllerNudgeFadeFrames{};
  void clearControllerNudge() noexcept {controllerNudge=0.f;controllerNudgeRemaining=controllerNudgeFadeFrames=0;}
  SmoothedParam trim{1.0f};
  SmoothedParam volume{0.85f};
  float eqLowDb{0.0f};
  float eqMidDb{0.0f};
  float eqHighDb{0.0f};
  float filterPos{0.0f}; // -1 LP .. 0 neutral .. +1 HP
  float fxSend{0.0f};
  DeckEcho echo;
  BeatPadEcho padEcho;
  unsigned echoResetGeneration{};
  BiquadFilter eqLowL, eqLowR, eqMidL, eqMidR, eqHighL, eqHighR;
  BiquadFilter lpL, lpR, hpL, hpR;
  StereoPitchShifter keyShifter;
  float peakMeter{0.0f};
};

struct MicChannelState {
  int inputChannelIndex{0};
  SmoothedParam gain{0.5f};      // Conservative default gain
  SmoothedParam dryWet{1.0f};
  SmoothedParam pan{0.0f};       // -1 L .. +1 R
  bool mute{false};
  bool solo{false};
  bool pfl{false};
  bool monitorEnabled{false};    // Must be explicitly enabled
  bool routeToMaster{true};
  bool routeToBooth{true};
  bool routeToStage{false};
  float hpfHz{85.0f};
  float eqLowDb{0.0f}, eqMidDb{0.0f}, eqHighDb{0.0f};
  BiquadFilter hpfL, hpfR, eqLowL, eqLowR, eqMidL, eqMidR, eqHighL, eqHighR;
  FeedbackSuppressor feedback;
  PluginRack rack;
  float inputPeak{0.0f};
  float outputPeak{0.0f};
  bool inputClipped{false};
  bool suddenSpike{false};
};

struct TalkoverConfig {
  bool enabled{false};
  bool manualOverride{false};
  float sensitivityDb{-28.0f};
  float depthDb{-12.0f};
  float attackMs{15.0f};
  float holdMs{250.0f};
  float releaseMs{450.0f};
  bool frequencySelective{false};
};

struct AudioDiagnostics {
  AudioBackendType backend{AudioBackendType::OfflineTest};
  double sampleRate{48000.0};
  std::size_t bufferSize{256};
  double estimatedLatencyMs{0.0};
  double lastProcessMs{0.0};
  double peakProcessMs{0.0};
  double dspLoadPercent{0.0};
  std::uint64_t underruns{0};
  std::uint64_t overruns{0};
  std::uint64_t clippingEvents{0};
  std::size_t activePlugins{0};
  std::size_t totalPluginLatencySamples{0};
  float masterPeak{0.0f};
  float masterTruePeak{0.0f};
  float masterRms{0.0f};
  float masterLufs{-70.0f};
  float limiterGainReduction{0.0f};
  float headroomDb{0.0f};
  bool deviceConnected{true};
  bool safeMode{false};
  bool emergencyMicMute{false};
  bool recording{false};
  std::uint64_t recordedFrames{0};
};

struct EngineOutputs {
  float* masterL{nullptr};
  float* masterR{nullptr};
  float* headphoneL{nullptr};
  float* headphoneR{nullptr};
  float* boothL{nullptr};
  float* boothR{nullptr};
  float* stageL{nullptr};
  float* stageR{nullptr};
  float* musicBusL{nullptr};
  float* musicBusR{nullptr};
  float* micBusL{nullptr};
  float* micBusR{nullptr};
};

// Shared 32-bit float real-time Professional Audio Engine for DJ & Concert Mode.
class AudioEngine {
public:
  static constexpr std::size_t kMaxDecks = 4;
  static constexpr std::size_t kMaxMics = 4;

  AudioEngine();

  void prepare(double sampleRate, std::size_t maxBlockSize);
  double sampleRate() const noexcept { return sampleRate_; }
  void setHardwareCapabilities(const HardwareCapabilities& caps);
  const HardwareCapabilities& hardwareCapabilities() const noexcept { return caps_; }
  void setPerformanceProfile(PerformanceProfile profile);
  PerformanceProfile performanceProfile() const noexcept { return profile_; }

  // Deck API (4 independent decks)
  void loadDeckBuffer(std::size_t deckIdx, const std::vector<float>& L, const std::vector<float>& R, float bpm = 120.0f);
  DeckState& deck(std::size_t idx) { return decks_.at(idx); }
  const DeckState& deck(std::size_t idx) const { return decks_.at(idx); }
  void setDeckEq(std::size_t idx, float lowDb, float midDb, float highDb, bool isolator = false);
  void setDeckFilter(std::size_t idx, float filterPos);
  void syncDeckBpm(std::size_t targetIdx, std::size_t sourceIdx);
  void setDeckLoop(std::size_t idx, double startSample, double endSample, bool enabled);
  void setDeckScratch(std::size_t idx, bool active, float velocity);
  static void seekDeckFrame(DeckState& d,double frame) noexcept;
  static bool backJumpDestinationReady(const DeckState& d,double target) noexcept;
  static double backJumpFrames(double bpm) noexcept {
    return std::isfinite(bpm)&&bpm>=40.&&bpm<=260.?48000.*120./bpm:0.;
  }

  // Master & Crossfader API
  void setCrossfader(float pos01, CrossfaderCurve curve);
  // Read by the render owner when publishing a coherent control snapshot.
  enum class DeckTransitionStatus { Idle, Running, Completed, Cancelled, Failed };
  bool startDeckTransition(int outgoing,double seconds,double incomingFrame=-1.0) noexcept;
  void cancelDeckTransition() noexcept;
  DeckTransitionStatus deckTransitionStatus() const noexcept { return transitionStatus_; }
  std::uint64_t deckTransitionSerial() const noexcept { return transitionSerial_; }
  float crossfaderPosition() const noexcept { return crossPos_; }
  CrossfaderCurve crossfaderCurve() const noexcept { return crossCurve_; }
  float masterGainTarget() const noexcept { return masterGain_.target(); }
  bool splitCueEnabled() const noexcept { return splitCue_; }
  float cueBlend() const noexcept { return cueBlend_; }
  void setMasterGain(float linear);
  void setMasterEq(float lowDb, float midDb, float highDb);
  void setMasterBalance(float pan);
  void setMasterMono(bool mono);
  void setMultibandEnabled(bool on);
  void setLimiterCeiling(float ceiling);
  void setSplitCue(bool enabled, float cueBlend);

  // Concert Mode: Dedicated Microphone Mixer & Talkover
  MicChannelState& mic(std::size_t idx) { return mics_.at(idx); }
  const MicChannelState& mic(std::size_t idx) const { return mics_.at(idx); }
  void setMicEq(std::size_t idx, float hpfHz, float lowDb, float midDb, float highDb);
  void applyMicPreset(std::size_t idx, const std::string& presetName);
  void setTalkover(const TalkoverConfig& cfg);
  float currentTalkoverGain() const noexcept { return talkoverGain_; }

  // Live Protection Safety System
  void setEmergencyMicMute(bool mute) noexcept;
  bool emergencyMicMuted() const noexcept { return emergencyMicMute_.load(std::memory_order_relaxed); }
  bool safeModeEnabled() const noexcept { return safeMode_.load(std::memory_order_relaxed); }
  void setSafeMode(bool on) noexcept;
  void simulateDeviceDisconnect(bool disconnected) noexcept;

  // Local WAV Recording (non-blocking audio thread capture + WAV serialization)
  void startRecording(RecordingSource src);
  void stopRecording();
  std::vector<std::uint8_t> exportRecordedWav16() const;

  // Real-time lock-free audio callback (no allocations, no blocking I/O).
  void process(
      const float* const* micIn,
      std::size_t micChannels,
      const float* samplerL,
      const float* samplerR,
      const float* auxL,
      const float* auxR,
      EngineOutputs& out,
      std::size_t numFrames) noexcept;

  AudioDiagnostics diagnostics() const noexcept;

private:
  float crossfadeGain(float x, CrossfaderCurve curve, bool isRight) const noexcept;
  void processDeck(std::size_t idx, float* outL, float* outR, float* pflL, float* pflR, std::size_t n) noexcept;
  void processMics(const float* const* micIn, std::size_t micChannels, float* micL, float* micR, float* pflL, float* pflR, std::size_t n) noexcept;

  double sampleRate_{48000.0};
  std::size_t maxBlockSize_{512};
  HardwareCapabilities caps_{};
  PerformanceProfile profile_{PerformanceProfile::Balanced};

  std::array<DeckState, kMaxDecks> decks_{};
  std::array<MicChannelState, kMaxMics> mics_{};

  // Preallocated scratch buffers (zero heap allocation inside process()).
  std::vector<float> bufMusicL_, bufMusicR_;
  std::vector<float> bufDeckL_, bufDeckR_;
  std::vector<float> bufMicL_, bufMicR_;
  std::vector<float> bufMicTmpL_, bufMicTmpR_;
  std::vector<float> bufPflL_, bufPflR_;

  // Master controls & processors
  DeckTransitionStatus transitionStatus_{DeckTransitionStatus::Idle};
  std::uint64_t transitionSerial_{};
  int transitionOutgoing_{0};
  std::size_t transitionElapsed_{}, transitionDuration_{};
  std::array<float,2> transitionInitial_{};
  bool transitionReady_{};
  bool transitionHold_{};
  std::array<float,2> transitionHeld_{};
  std::size_t transitionHoldFrames_{},transitionHoldRemaining_{},transitionRecoveryRemaining_{};
  float heldGain(std::size_t deck,std::size_t sample) const noexcept;
  void beginTransitionSettle() noexcept;
  float transitionGain(std::size_t deck,std::size_t sample) const noexcept;
  float crossPos_{0.5f};
  CrossfaderCurve crossCurve_{CrossfaderCurve::Smooth};
  SmoothedParam masterGain_{0.85f};
  SmoothedParam masterBalance_{0.0f};
  bool masterMono_{false};
  bool multibandOn_{false};
  float limiterCeiling_{0.98f};
  bool splitCue_{false};
  float cueBlend_{0.25f};
  BiquadFilter mstLowL_, mstLowR_, mstMidL_, mstMidR_, mstHighL_, mstHighR_;
  BiquadFilter mbLowL_, mbLowR_, mbHighL_, mbHighR_;
  float mbEnvLow_{0.0f}, mbEnvMid_{0.0f}, mbEnvHigh_{0.0f};
  LoudnessMeter masterMeter_;

  // Talkover state
  TalkoverConfig talkover_{};
  float talkoverEnv_{0.0f};
  float talkoverGain_{1.0f};
  std::size_t talkoverHoldSamples_{0};
  BiquadFilter talkDuckMidL_, talkDuckMidR_;

  // Safety & Diagnostics
  std::atomic<bool> emergencyMicMute_{false};
  std::atomic<bool> safeMode_{false};
  std::atomic_uint echoResetGeneration_{0};
  std::atomic<bool> deviceConnected_{true};
  std::atomic<std::uint64_t> underruns_{0};
  std::atomic<std::uint64_t> overruns_{0};
  std::atomic<std::uint64_t> clippingEvents_{0};
  double lastProcessMs_{0.0};
  double peakProcessMs_{0.0};
  float lastLimiterGr_{0.0f};

  // Recording buffer (preallocated ring/capture)
  std::atomic<bool> recording_{false};
  RecordingSource recSource_{RecordingSource::Master};
  std::vector<float> recL_;
  std::vector<float> recR_;
  std::size_t recWritePos_{0};
};

} // namespace djfila
