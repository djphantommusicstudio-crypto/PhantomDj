#pragma once
#include "audio_engine.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace djfila {

// Small, trivially copyable messages from the one UI/MIDI/LAN event thread.
// The render owner applies complete commands before processing a block.
enum class AudioControlOp : std::uint8_t {
  Play, PlayFrom, TogglePlay, StopReset, PauseRelease, SeekFrame, SeekFraction, JumpBeats,
  Rate, Volume, Trim, Eq, Filter, KeyLock, Slip, Reverse, Pfl, Match, LoopSet,
  Scratch, Bpm, PreviewStart, PreviewRestore, Crossfade, SplitCue, MasterGain,
  MicGain, MicMute, MicMonitor, MicEq, Talkover, TransitionStart, TransitionCancel, CueDown, CueUp, Echo, PadFx, PadFxReset, ControllerScratch, ControllerNudge
};
struct AudioControlCommand {
  AudioControlOp op{};
  int deck{};
  double a{}, b{}, c{}, d{};
  bool flag{}, second{};
  TalkoverConfig talkover{};
  std::uint32_t transportRevision{};
};
static_assert(std::is_trivially_copyable_v<AudioControlCommand>);

struct RealtimeDeckSnapshot {
  std::size_t count{};
  double playhead{},loopStart{},loopEnd{},transportCueFrame{};
  std::uint32_t transportCueEpoch{};
  int fxSlot{-1},fxPendingSlot{-1};
  std::uint32_t transportRevision{},backJumpSerial{};
  bool backJumpPending{};
  int backJumpResult{};
  float effectiveRate{1};
  bool halfBusy{};
  bool halfSpeedBusy() const noexcept {return halfBusy;}
  float rate{1},bpm{120},peakMeter{},trim{1},filterPos{},fxSend{},volume{0.85f},eqLowDb{},eqMidDb{},eqHighDb{};
  bool stream{},playing{},reverse{},slipMode{},scratching{},loopEnabled{},keyLock{},pfl{},cuePreviewOnly{},isolatorMode{},transportCueDown{},transportCueHeld{};
  PlaybackAvailability decodeStatus{PlaybackAvailability::Ready};
  std::size_t frames() const noexcept { return count; }
};
struct RealtimeMicSnapshot {
  float gain{},hpfHz{},eqLowDb{},eqMidDb{},eqHighDb{};
  bool mute{},monitorEnabled{};
};
struct RealtimeEngineSnapshot {
  std::array<RealtimeDeckSnapshot,AudioEngine::kMaxDecks> decks{};
  std::array<RealtimeMicSnapshot,AudioEngine::kMaxMics> mics{};
  AudioDiagnostics diagnostics{};
  float talkoverGain{1},crossfade{0.5f},masterGain{0.85f},cueBlend{0.25f};
  int curve{1};
  bool splitCue{};
  AudioEngine::DeckTransitionStatus transitionStatus{AudioEngine::DeckTransitionStatus::Idle};
  std::uint64_t rejectedHandled{},transitionSerial{};
};

// One writer, many readers. All object-representation words are atomic; unlike
// a seqlock over ordinary fields, even a failed read has no C++ data race.
// A bounded retry returns false rather than making the UI or callback wait.
template<class T> class AtomicAudioSnapshot {
  static_assert(std::is_trivially_copyable_v<T>);
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  static constexpr std::size_t words=(sizeof(T)+sizeof(std::uint64_t)-1)/sizeof(std::uint64_t);
public:
  void publish(const T& value) noexcept {
    std::array<std::uint64_t,words> raw{};
    std::memcpy(raw.data(),&value,sizeof(T));
    sequence_.fetch_add(1,std::memory_order_seq_cst);
    for(std::size_t i=0;i<words;++i) data_[i].store(raw[i],std::memory_order_seq_cst);
    sequence_.fetch_add(1,std::memory_order_seq_cst);
  }
  bool read(T& value) const noexcept {
    for (int attempt=0;attempt<4;++attempt) {
      const auto seq=sequence_.load(std::memory_order_seq_cst);
      if (!seq || (seq&1)) continue;
      std::array<std::uint64_t,words> raw{};
      for(std::size_t i=0;i<words;++i) raw[i]=data_[i].load(std::memory_order_seq_cst);
      if (seq==sequence_.load(std::memory_order_seq_cst)) {
        std::memcpy(static_cast<void*>(&value),raw.data(),sizeof(T)); return true;
      }
    }
    return false;
  }
private:
  std::atomic<std::uint64_t> sequence_{};
  std::array<std::atomic<std::uint64_t>,words> data_{};
};

// SPSC control queue with a single narrow coalescing rule: adjacent tempo
// writes for the same deck replace the unread tail value. All other commands,
// including a Match/seek/transport barrier, retain FIFO order. A per-slot
// try-lock prevents modifying data the render owner is already copying.
// The render owner never waits; on contention it retries on the next block.
template<std::size_t Capacity> class RealtimeCommandQueue {
  static_assert((Capacity & (Capacity-1))==0);
  struct Slot {
    std::atomic_flag busy{};
    AudioControlCommand command{};
  };
public:
  bool push(const AudioControlCommand& cmd) noexcept {
    const auto head=head_.load(std::memory_order_relaxed);
    auto tail=tail_.load(std::memory_order_acquire);
    const bool scratchMotion=cmd.op==AudioControlOp::ControllerScratch && cmd.flag && !cmd.second;
    const bool nudgeMotion=cmd.op==AudioControlOp::ControllerNudge && cmd.a!=0.;
    if ((cmd.op==AudioControlOp::Rate || (cmd.op==AudioControlOp::Echo && cmd.a>0.) ||
         scratchMotion || nudgeMotion) && head!=tail) {
      auto& previous=slots_[(head-1)&(Capacity-1)];
      if (!previous.busy.test_and_set(std::memory_order_acquire)) {
        // Consumer advances tail before releasing the slot. Revalidate that
        // this is still unread after acquiring its flag.
        tail=tail_.load(std::memory_order_acquire);
        const bool replace=head!=tail &&
            previous.command.op==cmd.op &&
            (cmd.op!=AudioControlOp::Echo || previous.command.a>0.) &&
            (!scratchMotion || (previous.command.flag && !previous.command.second && previous.command.b==cmd.b)) &&
            (!nudgeMotion || (previous.command.a!=0. && previous.command.b==cmd.b)) &&
            previous.command.deck==cmd.deck;
        if (replace) previous.command=cmd;
        previous.busy.clear(std::memory_order_release);
        if (replace) return true;
      }
    }
    tail=tail_.load(std::memory_order_acquire);
    const auto next=(head+1)&(Capacity-1);
    if (next==tail) return false;
    slots_[head].command=cmd;
    head_.store(next,std::memory_order_release);
    return true;
  }
  bool pop(AudioControlCommand& cmd) noexcept {
    const auto tail=tail_.load(std::memory_order_relaxed);
    if (tail==head_.load(std::memory_order_acquire)) return false;
    auto& slot=slots_[tail];
    if (slot.busy.test_and_set(std::memory_order_acquire)) return false;
    cmd=slot.command;
    tail_.store((tail+1)&(Capacity-1),std::memory_order_release);
    slot.busy.clear(std::memory_order_release);
    return true;
  }
  std::size_t available() const noexcept {
    return (head_.load(std::memory_order_acquire)-tail_.load(std::memory_order_acquire))&(Capacity-1);
  }
  void clear() noexcept {
    tail_.store(head_.load(std::memory_order_acquire),std::memory_order_release);
  }
private:
  std::array<Slot,Capacity> slots_{};
  std::atomic_size_t head_{},tail_{};
};

class RealtimeControlPlane {
public:
  static constexpr std::size_t kCapacity=512;
  static constexpr std::size_t kCommandsPerBlock=32;

  bool submit(const AudioControlCommand& cmd) noexcept {
    if (!valid(cmd)) return false;
    if (pending_.push(cmd)) return true;
    // Never silently lose a stop/scratch-release command. Overflow is a
    // deliberate transport safety stop, not an unbounded render-thread wait.
    rejected_.fetch_add(1,std::memory_order_relaxed);
    overflow_.store(true,std::memory_order_release);
    return false;
  }
  void drain(AudioEngine& engine,std::size_t maxCommands=kCommandsPerBlock) noexcept {
    if (overflow_.exchange(false,std::memory_order_acq_rel)) {
      pending_.clear();
      emergencyStop(engine);
      return;
    }
    AudioControlCommand cmd;
    std::size_t n=0;
    while (n<maxCommands && pending_.pop(cmd)) { apply(engine,cmd); ++n; }
    if (overflow_.exchange(false,std::memory_order_acq_rel)) {
      pending_.clear();
      emergencyStop(engine);
    }
  }
  // Call only with the render owner stopped or under the documented cold-edit guard.
  void clearPending() noexcept { pending_.clear(); overflow_.store(false,std::memory_order_release); }
  std::uint64_t rejected() const noexcept { return rejected_.load(std::memory_order_relaxed); }
  bool hasPending() const noexcept { return pending_.available()!=0 || overflow_.load(std::memory_order_acquire); }
  bool splitCueEnabled() const noexcept { return splitCue_; }
  void setSplitCueState(bool v) noexcept { splitCue_=v; }

  // Shared by the GUI dispatcher and the render owner. Monitoring is not
  // manual takeover; audible A/B manipulation and new C/D playback are.
  static bool takesOverTransition(const AudioControlCommand& c,bool playing,
                                  bool scratching,std::size_t frames) noexcept {
    if (!valid(c)) return false;
    switch(c.op) {
    case AudioControlOp::Crossfade:case AudioControlOp::TransitionCancel:return true;
    default:break;
    }
    if(c.deck<0 || c.deck>=int(AudioEngine::kMaxDecks))return false;
    if(c.op==AudioControlOp::Scratch)
      return frames && (c.flag || scratching || std::abs(c.b)>1e-4);
    if(c.op==AudioControlOp::ControllerScratch) return frames && c.flag && (c.second || scratching);
    if(c.op==AudioControlOp::ControllerNudge) return frames && playing && c.a!=0.;
    if(c.op==AudioControlOp::CueDown) return frames!=0;
    if(c.op==AudioControlOp::CueUp) return false;
    if(c.deck>=2) {
      // A third audible deck violates Automate's two-deck contract.
      return frames && (c.op==AudioControlOp::PlayFrom ||
                        (c.op==AudioControlOp::Play && c.flag && !playing) ||
                        (c.op==AudioControlOp::TogglePlay && !playing));
    }
    switch(c.op) {
    case AudioControlOp::Play:case AudioControlOp::PlayFrom:case AudioControlOp::TogglePlay:
    case AudioControlOp::StopReset:case AudioControlOp::PauseRelease:
    case AudioControlOp::SeekFrame:case AudioControlOp::SeekFraction:case AudioControlOp::JumpBeats:
    case AudioControlOp::Rate:case AudioControlOp::Volume:case AudioControlOp::Trim:
    case AudioControlOp::Eq:case AudioControlOp::Filter:case AudioControlOp::Echo:case AudioControlOp::KeyLock:
    case AudioControlOp::Slip:case AudioControlOp::Reverse:case AudioControlOp::Match:
    case AudioControlOp::LoopSet:case AudioControlOp::PreviewStart:case AudioControlOp::PreviewRestore:
      return true;
    default:return false;
    }
  }

  enum class MatchFailure { None, Unloaded, UnknownTempo, UnsafeTransport, RateRange };
  struct MatchPlan {
    MatchFailure failure{MatchFailure::None};
    float rate{};
    double frame{};
    bool phase{};
  };
  // Shared by the UI admission screen and render owner. The latter always
  // recalculates from the actual transport after earlier queued commands.
  template<class Target,class Source>
  static MatchPlan planMatch(const Target& d,const Source& p,double sourceOffset,double targetOffset) noexcept {
    MatchPlan out;
    if (!d.frames() || !p.frames()) {out.failure=MatchFailure::Unloaded;return out;}
    if (!std::isfinite(d.bpm)||!std::isfinite(p.bpm)||d.bpm<20||p.bpm<20||
        !std::isfinite(sourceOffset)||!std::isfinite(targetOffset)||
        !std::isfinite(d.playhead)||!std::isfinite(p.playhead)) {
      out.failure=MatchFailure::UnknownTempo;return out;
    }
    if (d.halfSpeedBusy()||p.halfSpeedBusy()||d.reverse||p.reverse||d.scratching||p.scratching||d.loopEnabled||p.loopEnabled||
        d.cuePreviewOnly||p.cuePreviewOnly||d.transportCueHeld||p.transportCueHeld) {out.failure=MatchFailure::UnsafeTransport;return out;}
    const double rate=double(p.bpm)*p.rate/d.bpm;
    if (!std::isfinite(rate)||rate<0.5||rate>2.) {out.failure=MatchFailure::RateRange;return out;}
    out.rate=float(rate);
    out.frame=d.playhead;
    // Mixed Key Lock introduces different measured output delay. Do not
    // claim phase alignment or seek on a guessed compensation.
    if (d.keyLock!=p.keyLock) return out;
    const double srcPeriod=48000.*60./p.bpm,dstPeriod=48000.*60./d.bpm;
    const double phase=std::fmod(std::fmod(p.playhead-sourceOffset*48000.,srcPeriod)+srcPeriod,srcPeriod)/srcPeriod;
    const double anchor=targetOffset*48000.+phase*dstPeriod;
    const double first=std::ceil(-anchor/dstPeriod);
    const double last=std::floor((double(d.frames())-2.-anchor)/dstPeriod);
    if (!std::isfinite(anchor)||first>last) return out; // no in-track alignment
    const double nearest=std::clamp(std::round((d.playhead-anchor)/dstPeriod),first,last);
    const double frame=anchor+nearest*dstPeriod;
    if (!std::isfinite(frame)||frame<0.||frame>double(d.frames())-2.) return out;
    out.frame=frame;out.phase=true;return out;
  }

  void apply(AudioEngine& e,const AudioControlCommand& c) noexcept {
    if (!valid(c)) return;
    switch(c.op) {
    case AudioControlOp::TransitionStart:
      if(e.startDeckTransition(c.deck,c.a,c.b))for(std::size_t i=0;i<AudioEngine::kMaxDecks;++i){auto& d=e.deck(i);d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.clearControllerNudge();++d.transportRevision;}
      return;
    case AudioControlOp::TransitionCancel:e.cancelDeckTransition();return;
    case AudioControlOp::Crossfade:
      e.setCrossfader(float(c.a),static_cast<CrossfaderCurve>(int(std::clamp(c.b,0.,2.)))); return;
    case AudioControlOp::MasterGain:e.setMasterGain(float(c.a)); return;
    case AudioControlOp::SplitCue: splitCue_=c.flag; e.setSplitCue(c.flag,float(c.a)); return;
    case AudioControlOp::Talkover: e.setTalkover(c.talkover); return;
    case AudioControlOp::MicGain:e.mic(c.deck).gain.setTarget(float(std::clamp(c.a,0.,0.9)));return;
    case AudioControlOp::MicMute:e.mic(c.deck).mute=c.flag;return;
    case AudioControlOp::MicMonitor:e.mic(c.deck).monitorEnabled=c.flag;return;
    case AudioControlOp::MicEq:e.setMicEq(c.deck,float(c.a),float(c.b),float(c.c),float(c.d));return;
    default: break;
    }
    auto& d=e.deck(c.deck);
    // Dedicated local platter gestures preserve the user's tempo, ordinary
    // Scratch commands and transport ownership. Epoch checks reject packets
    // belonging to a replaced track; explicit release affects only this owner.
    if(c.op==AudioControlOp::ControllerScratch) {
      if(c.b!=double(d.transportCueEpoch))return;
      if(!c.flag) {
        if(d.controllerScratching) {
          e.setDeckScratch(c.deck,false,0.f);
          if(d.keyLock)d.keyShifter.reset();
        }
        return;
      }
      if(c.second) {
        if(!d.frames() || d.scratching || d.transportCueHeld || d.transportCueDown || d.cuePreviewOnly)return;
        e.cancelDeckTransition();
        e.setDeckScratch(c.deck,true,0.f);d.controllerScratching=true;
      } else if(d.controllerScratching && d.scratching) {
        e.setDeckScratch(c.deck,true,float(std::clamp(c.a,-4.,4.)));
      }
      return;
    }
    if(c.op==AudioControlOp::ControllerNudge) {
      if(c.b!=double(d.transportCueEpoch))return;
      if(c.a==0.) {d.clearControllerNudge();return;}
      if(!d.frames() || !d.playing || d.scratching || d.reverse || d.halfSpeedBusy() ||
         d.transportCueDown || d.transportCueHeld || d.cuePreviewOnly ||
         d.backJumpPending || e.safeModeEnabled() ||
         d.decodeStatus.load()!=PlaybackAvailability::Ready)return;
      e.cancelDeckTransition();
      d.controllerNudge=float(std::clamp(c.a,-.08,.08));
      // Sample-clock expiry: no GUI timer, no saved/restored rate, and no
      // possibility of a missing packet leaving an altered tempo in place.
      d.controllerNudgeRemaining=std::size_t(std::max(1.,std::round(e.sampleRate()*.060)));
      d.controllerNudgeFadeFrames=std::size_t(std::max(1.,std::round(e.sampleRate()*.020)));
      return;
    }
    if(c.op==AudioControlOp::PadFxReset) {d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.clearControllerNudge();++d.transportRevision;return;}
    if(c.op==AudioControlOp::PadFx) {
      if(c.b!=double(d.transportCueEpoch))return;
      if(c.a==7.) {d.padEcho.off();d.cancelBackJump();d.halfTarget=false;d.halfExitPad=-1;++d.transportRevision;return;}
      if(!c.flag||!d.frames()||!d.playing||d.transportCueHeld||d.transportCueDown||d.cuePreviewOnly||d.scratching||d.reverse||d.loopEnabled||d.slipMode||e.safeModeEnabled()||e.deckTransitionStatus()==AudioEngine::DeckTransitionStatus::Running||d.decodeStatus.load()!=PlaybackAvailability::Ready||std::abs(c.c-d.bpm)>.01||std::abs(c.d-d.rate)>.0001)return;
      if(c.a==5.) {
        d.clearControllerNudge();
        if(d.rate<1.f || d.keyLock || d.backJumpPending ||
           c.transportRevision!=d.transportRevision)return;
        // Wait for the old beat overlay's bounded fade before changing speed.
        if(!d.halfTarget)++d.transportRevision;
        d.padEcho.off();d.halfTarget=true;d.halfExitPad=-1;return;
      }
      if(d.halfSpeedBusy()) {
        // Back2b cannot be admitted against a transitioning rate. A later
        // explicit press can use the settled source history.
        if(c.a==6.)return;
        d.halfTarget=false;d.halfExitPad=int(c.a);++d.transportRevision;
        if(d.halfFactor==1.f){d.padEcho.start(d.halfExitPad,d.bpm,d.rate);d.halfExitPad=-1;}return;
      }
      if(c.a==6.){
        if(d.backJumpPending)return;
        if(c.transportRevision!=d.transportRevision){d.backJumpResult=4;return;}
        const auto distance=e.backJumpFrames(d.bpm);
        if(distance<=0.||!e.backJumpDestinationReady(d,d.playhead-distance)){d.backJumpResult=4;return;}
        d.backJumpDistance=distance;d.backJumpPending=true;d.backJumpResult=1;return;
      }
      d.cancelBackJump();++d.transportRevision;
      d.padEcho.start(int(c.a),d.bpm,d.rate);return;
    }
    if(c.op==AudioControlOp::Match && (d.halfSpeedBusy() || e.deck(std::size_t(c.deck^1)).halfSpeedBusy()))return;
    if(c.op==AudioControlOp::KeyLock && c.flag && d.halfSpeedBusy())return;
    switch(c.op) {
    case AudioControlOp::Play:case AudioControlOp::PlayFrom:case AudioControlOp::TogglePlay:
    case AudioControlOp::StopReset:case AudioControlOp::PauseRelease:case AudioControlOp::SeekFrame:
    case AudioControlOp::SeekFraction:case AudioControlOp::JumpBeats:case AudioControlOp::Reverse:
    case AudioControlOp::LoopSet:case AudioControlOp::Scratch:case AudioControlOp::PreviewStart:
    case AudioControlOp::PreviewRestore:
      if(d.controllerScratching) {
        e.setDeckScratch(c.deck,false,0.f);
        if(d.keyLock)d.keyShifter.reset();
      }
      break;
    default:break;
    }
    switch(c.op) {
    case AudioControlOp::Play:case AudioControlOp::PlayFrom:case AudioControlOp::TogglePlay:
    case AudioControlOp::StopReset:case AudioControlOp::PauseRelease:case AudioControlOp::SeekFrame:
    case AudioControlOp::SeekFraction:case AudioControlOp::JumpBeats:case AudioControlOp::Rate:
    case AudioControlOp::KeyLock:case AudioControlOp::Slip:case AudioControlOp::Reverse:case AudioControlOp::Match:
    case AudioControlOp::LoopSet:case AudioControlOp::Scratch:case AudioControlOp::Bpm:
    case AudioControlOp::PreviewStart:case AudioControlOp::PreviewRestore:case AudioControlOp::CueDown:
    case AudioControlOp::CueUp:case AudioControlOp::Filter:
      d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.clearControllerNudge();++d.transportRevision;break;
    default:break;
    }
    if ((c.op==AudioControlOp::CueDown || c.op==AudioControlOp::CueUp) &&
        c.a!=double(d.transportCueEpoch)) return;
    if (c.op==AudioControlOp::CueDown && (d.transportCueDown || !d.frames() ||
        d.cuePreviewOnly || d.scratching)) return;
    if (c.op==AudioControlOp::Match && planMatch(d,e.deck(std::size_t(c.deck^1)),c.a,c.b).failure!=MatchFailure::None) return;
    if(takesOverTransition(c,d.playing,d.scratching,d.frames())) e.cancelDeckTransition();
    auto seek=[&](double frame) noexcept { e.seekDeckFrame(d,frame); };
    auto start=[&]() noexcept {
      if (!d.frames()) { d.playing=false;return; }
      if(d.decodeStatus.load()==PlaybackAvailability::Failed) {
        if(d.stream) d.stream->retry();
        d.starvedFrames=0;
        d.decodeStatus.store(PlaybackAvailability::Ready,std::memory_order_relaxed);
      } else if(d.decodeStatus.load()==PlaybackAvailability::EndOfStream && !d.reverse) seek(0);
      d.playing=true;
    };
    // Any competing transport action cancels audition first, then runs
    // normally. EQ/level/filter/PFL adjustments leave the held cue intact.
    const bool wasTransportCueHeld=d.transportCueHeld;
    const auto cancelCue=[&]() noexcept {
      if (d.transportCueHeld) {
        d.playing=false;
        d.playhead=std::clamp(d.transportCueFrame,0.,double(d.frames()?d.frames()-1:0));
        d.starvedFrames=0;
        if (d.keyLock) d.keyShifter.reset();
        d.echo.reset();
      }
      d.transportCueHeld=false; d.transportCueDown=false;
    };
    switch(c.op) {
    case AudioControlOp::Play:case AudioControlOp::PlayFrom:case AudioControlOp::TogglePlay:
    case AudioControlOp::StopReset:case AudioControlOp::PauseRelease:
    case AudioControlOp::SeekFrame:case AudioControlOp::SeekFraction:case AudioControlOp::JumpBeats:
    case AudioControlOp::Scratch:case AudioControlOp::Reverse:case AudioControlOp::LoopSet:
    case AudioControlOp::PreviewStart:case AudioControlOp::PreviewRestore:
      cancelCue();break;
    default:break;
    }
    switch(c.op) {
    case AudioControlOp::CueDown: {
      d.transportCueDown=true;
      d.transportCueFrame=std::clamp(d.transportCueFrame,0.,double(d.frames()-1));
      if (d.playing) {
        d.playing=false; seek(d.transportCueFrame);
      } else if (std::abs(d.playhead-d.transportCueFrame)>1.0) {
        d.transportCueFrame=std::clamp(d.playhead,0.,double(d.frames()-1));
      } else if (c.flag && !d.reverse && !d.loopEnabled &&
                 d.decodeStatus.load()!=PlaybackAvailability::Failed) {
        seek(d.transportCueFrame);start();d.transportCueHeld=d.playing;
      }
      break;}
    case AudioControlOp::CueUp:cancelCue();break;
    case AudioControlOp::Play: if(c.flag) start();else {d.playing=false;d.echo.reset();}break;
    case AudioControlOp::PlayFrom:seek(c.a);start();break;
    case AudioControlOp::TogglePlay: if(wasTransportCueHeld || d.playing){d.playing=false;d.echo.reset();}else start();break;
    case AudioControlOp::StopReset:d.playing=false;e.setDeckScratch(c.deck,false,0);seek(0);break;
    case AudioControlOp::PauseRelease:d.playing=false;d.echo.reset();e.setDeckScratch(c.deck,false,0);break;
    case AudioControlOp::SeekFrame:seek(c.a);break;
    case AudioControlOp::SeekFraction:seek(std::clamp(c.a,0.,1.)*d.frames());break;
    case AudioControlOp::JumpBeats:if(d.bpm>0)seek(d.playhead+60./d.bpm*c.a*48000.);break;
    case AudioControlOp::Rate:d.rate=float(std::clamp(c.a,0.5,2.));break;
    case AudioControlOp::Volume:d.volume.setTarget(float(std::clamp(c.a,0.,1.)));break;
    case AudioControlOp::Trim:d.trim.setTarget(float(std::clamp(c.a,0.,2.)));break;
    case AudioControlOp::Eq:e.setDeckEq(c.deck,float(c.a),float(c.b),float(c.c),d.isolatorMode);break;
    case AudioControlOp::Filter:e.setDeckFilter(c.deck,float(c.a));break;
    case AudioControlOp::Echo:d.fxSend=float(std::clamp(c.a,0.,1.));d.echo.setTarget(d.fxSend);break;
    case AudioControlOp::KeyLock:if(d.keyLock!=c.flag)d.keyShifter.reset();d.keyLock=c.flag;break;
    case AudioControlOp::Slip:d.slipMode=c.flag;break;
    case AudioControlOp::Reverse:if(d.reverse!=c.flag){if(d.keyLock)d.keyShifter.reset();d.echo.reset();}d.reverse=c.flag;break;
    case AudioControlOp::Pfl:d.pfl=c.flag;break;
    case AudioControlOp::Match:{
      const auto plan=planMatch(d,e.deck(std::size_t(c.deck^1)),c.a,c.b);
      if (plan.failure==MatchFailure::None) {
        d.rate=plan.rate;
        if(plan.phase)seek(plan.frame);
      }
      break;}
    case AudioControlOp::LoopSet:e.setDeckLoop(c.deck,c.a,std::min(c.b,double(d.frames())),c.flag);break;
    case AudioControlOp::Scratch:{
      const bool wasScratching=d.scratching;
      e.setDeckScratch(c.deck,c.flag,float(c.a));
      if(wasScratching && !c.flag && d.keyLock)d.keyShifter.reset();
      if(!c.flag && std::abs(c.b)>1e-4 && d.frames()) seek(d.playhead+c.b*480.);
      break;}
    case AudioControlOp::Bpm:d.bpm=float(std::clamp(c.a,40.,260.));break;
    case AudioControlOp::PreviewStart:
      d.echo.reset();d.cuePreviewOnly=true;d.pfl=true;if(c.flag)seek(c.a);start();break;
    case AudioControlOp::PreviewRestore:
      d.cuePreviewOnly=false;d.pfl=c.second;seek(c.a);if(c.flag)start();else d.playing=false;break;
    default:break;
    }
  }
  static RealtimeEngineSnapshot capture(const AudioEngine& e) noexcept {
    RealtimeEngineSnapshot s{};
    for(std::size_t i=0;i<s.decks.size();++i) {
      const auto& d=e.deck(i);auto& o=s.decks[i];
      o.count=d.frames();o.playhead=d.playhead;o.loopStart=d.loopStart;o.loopEnd=d.loopEnd;
      o.transportCueFrame=d.transportCueFrame;o.transportCueEpoch=d.transportCueEpoch;o.fxSlot=d.padEcho.slot();o.fxPendingSlot=d.padEcho.pendingSlot();o.transportRevision=d.transportRevision;o.backJumpSerial=d.backJumpSerial;o.backJumpPending=d.backJumpPending;o.backJumpResult=d.backJumpResult;
      o.transportCueDown=d.transportCueDown;o.transportCueHeld=d.transportCueHeld;
      o.halfBusy=d.halfSpeedBusy();o.effectiveRate=d.effectiveRate();
      if(d.halfTarget && d.halfFactor==.5f)o.fxSlot=5;
      if(o.halfBusy && (!d.halfTarget || d.halfFactor!=.5f))o.fxPendingSlot=d.halfExitPad>=0?d.halfExitPad:5;
      o.rate=d.rate;o.bpm=d.bpm;o.peakMeter=d.peakMeter;o.trim=d.trim.target();o.filterPos=d.filterPos;
      o.fxSend=d.fxSend;o.volume=d.volume.target();o.eqLowDb=d.eqLowDb;o.eqMidDb=d.eqMidDb;o.eqHighDb=d.eqHighDb;o.stream=d.stream!=nullptr;o.playing=d.playing;
      o.reverse=d.reverse;o.slipMode=d.slipMode;o.scratching=d.scratching;o.loopEnabled=d.loopEnabled;
      o.keyLock=d.keyLock;o.pfl=d.pfl;o.cuePreviewOnly=d.cuePreviewOnly;o.isolatorMode=d.isolatorMode;
      o.decodeStatus=d.decodeStatus.load(std::memory_order_relaxed);
    }
    for(std::size_t i=0;i<s.mics.size();++i) {
      const auto& m=e.mic(i);s.mics[i]={m.gain.target(),m.hpfHz,m.eqLowDb,m.eqMidDb,m.eqHighDb,m.mute,m.monitorEnabled};
    }
    s.diagnostics=e.diagnostics();s.talkoverGain=e.currentTalkoverGain();
    s.transitionStatus=e.deckTransitionStatus();s.transitionSerial=e.deckTransitionSerial();
    s.crossfade=e.crossfaderPosition();s.curve=int(e.crossfaderCurve());s.masterGain=e.masterGainTarget();
    s.splitCue=e.splitCueEnabled();s.cueBlend=e.cueBlend();
    return s;
  }
  void publish(const AudioEngine& e) noexcept { auto s=capture(e);s.rejectedHandled=rejectedHandled_;snapshot_.publish(s); }
  bool read(RealtimeEngineSnapshot& s) const noexcept { return snapshot_.read(s); }
  static bool valid(const AudioControlCommand& c) noexcept {
    if (!std::isfinite(c.a)||!std::isfinite(c.b)||!std::isfinite(c.c)||!std::isfinite(c.d)) return false;
    switch(c.op) {
    case AudioControlOp::Crossfade:case AudioControlOp::MasterGain:case AudioControlOp::SplitCue:return true;
    case AudioControlOp::PadFx:
      return c.deck>=0&&c.deck<int(AudioEngine::kMaxDecks)&&(c.a==0.||c.a==1.||c.a==2.||c.a==3.||c.a==4.||c.a==5.||c.a==6.||c.a==7.)&&c.b>=0.&&c.b<=4294967295.&&std::floor(c.b)==c.b;
    case AudioControlOp::ControllerScratch:case AudioControlOp::ControllerNudge:
      return c.deck>=0&&c.deck<int(AudioEngine::kMaxDecks)&&c.b>=0.0&&
        c.b<=4294967295.0&&std::floor(c.b)==c.b;
    case AudioControlOp::CueDown:case AudioControlOp::CueUp:
      return c.deck>=0&&c.deck<int(AudioEngine::kMaxDecks)&&c.a>=0.0&&
        c.a<=4294967295.0&&std::floor(c.a)==c.a;
    case AudioControlOp::Talkover:return std::isfinite(c.talkover.sensitivityDb)&&std::isfinite(c.talkover.depthDb)&&
      std::isfinite(c.talkover.attackMs)&&std::isfinite(c.talkover.holdMs)&&std::isfinite(c.talkover.releaseMs);
    default:return c.deck>=0&&c.deck<int(AudioEngine::kMaxDecks);
    }
  }
private:
  void emergencyStop(AudioEngine& e) noexcept {
    e.cancelDeckTransition();
    for(std::size_t i=0;i<AudioEngine::kMaxDecks;++i) {
      auto& d=e.deck(i);
      if(d.transportCueHeld) {
        d.playhead=std::clamp(d.transportCueFrame,0.,double(d.frames()?d.frames()-1:0));
        if(d.keyLock)d.keyShifter.reset();
      }
      d.transportCueHeld=false;d.transportCueDown=false;
      d.playing=false;d.cuePreviewOnly=false;d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.clearControllerNudge();d.backJumpGain=1.f;++d.transportRevision;e.setDeckScratch(i,false,0);
    }
    // No private or live-microphone signal survives a discarded safety command.
    e.setEmergencyMicMute(true);splitCue_=false;e.setSplitCue(false,0.f);
    rejectedHandled_=rejected_.load(std::memory_order_relaxed);
  }
  std::uint64_t rejectedHandled_{};
  RealtimeCommandQueue<kCapacity> pending_;
  AtomicAudioSnapshot<RealtimeEngineSnapshot> snapshot_;
  std::atomic<std::uint64_t> rejected_{};
  std::atomic_bool overflow_{};
  bool splitCue_{}; // only the render owner, or synchronized cold path, touches it
};
}
