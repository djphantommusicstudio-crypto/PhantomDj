#include "djfila/audio_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace djfila {

AudioEngine::AudioEngine() {
  prepare(48000.0, 256);
}

void AudioEngine::prepare(double sampleRate, std::size_t maxBlockSize) {
  sampleRate_ = std::max(8000.0, sampleRate);
  maxBlockSize_ = std::max<std::size_t>(64, maxBlockSize);

  bufMusicL_.assign(maxBlockSize_, 0.0f);
  bufMusicR_.assign(maxBlockSize_, 0.0f);
  bufDeckL_.assign(maxBlockSize_, 0.0f);
  bufDeckR_.assign(maxBlockSize_, 0.0f);
  bufMicL_.assign(maxBlockSize_, 0.0f);
  bufMicR_.assign(maxBlockSize_, 0.0f);
  bufMicTmpL_.assign(maxBlockSize_, 0.0f);
  bufMicTmpR_.assign(maxBlockSize_, 0.0f);
  bufPflL_.assign(maxBlockSize_, 0.0f);
  bufPflR_.assign(maxBlockSize_, 0.0f);

  // Preallocate 30 seconds of stereo capture buffer for non-blocking recording tests/sessions.
  const std::size_t recCap = static_cast<std::size_t>(sampleRate_ * 30.0);
  recL_.assign(recCap, 0.0f);
  recR_.assign(recCap, 0.0f);
  recWritePos_ = 0;

  masterGain_.prepare(sampleRate_, 12.0f);
  masterBalance_.prepare(sampleRate_, 12.0f);
  masterMeter_.prepare(sampleRate_);
  setMasterEq(0.0f, 0.0f, 0.0f);

  mbLowL_.setParams(BiquadFilter::Type::LowPass, sampleRate_, 220.0f, 0.707f);
  mbLowR_.setParams(BiquadFilter::Type::LowPass, sampleRate_, 220.0f, 0.707f);
  mbHighL_.setParams(BiquadFilter::Type::HighPass, sampleRate_, 3200.0f, 0.707f);
  mbHighR_.setParams(BiquadFilter::Type::HighPass, sampleRate_, 3200.0f, 0.707f);
  talkDuckMidL_.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1800.0f, 0.9f, -6.0f);
  talkDuckMidR_.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1800.0f, 0.9f, -6.0f);

  for (std::size_t i = 0; i < kMaxDecks; ++i) {
    decks_[i].trim.prepare(sampleRate_, 10.0f);
    decks_[i].volume.prepare(sampleRate_, 10.0f);
    decks_[i].keyShifter.reset();
    decks_[i].echo.prepare(sampleRate_);
    decks_[i].padEcho.prepare(sampleRate_);
    decks_[i].cancelBackJump();decks_[i].clearHalfSpeed();decks_[i].clearControllerNudge();
    if(decks_[i].controllerScratching){decks_[i].controllerScratching=false;decks_[i].scratching=false;decks_[i].scratchVelocity=0.f;}
    decks_[i].backJumpGain=1.f;++decks_[i].transportRevision;
    setDeckEq(i, 0.0f, 0.0f, 0.0f, false);
    setDeckFilter(i, 0.0f);
  }

  for (std::size_t i = 0; i < kMaxMics; ++i) {
    mics_[i].inputChannelIndex = static_cast<int>(i);
    mics_[i].gain.prepare(sampleRate_, 15.0f);
    mics_[i].dryWet.prepare(sampleRate_, 15.0f);
    mics_[i].pan.prepare(sampleRate_, 15.0f);
    mics_[i].feedback.prepare(sampleRate_);
    mics_[i].rack.prepare(sampleRate_, maxBlockSize_);
    setMicEq(i, 85.0f, 0.0f, 0.0f, 0.0f);
  }
}

void AudioEngine::setHardwareCapabilities(const HardwareCapabilities& caps) {
  caps_ = caps;
}

void AudioEngine::setPerformanceProfile(PerformanceProfile profile) {
  profile_ = profile;
  switch (profile) {
    case PerformanceProfile::UltraLowLatency:
      prepare(sampleRate_, 128);
      break;
    case PerformanceProfile::Balanced:
      prepare(sampleRate_, 256);
      break;
    case PerformanceProfile::HighQuality:
      prepare(96000.0, 512);
      break;
    case PerformanceProfile::MobileBatterySaver:
      prepare(44100.0, 1024);
      break;
    case PerformanceProfile::ConcertStability:
      prepare(48000.0, 512);
      break;
  }
}

void AudioEngine::loadDeckBuffer(std::size_t deckIdx, const std::vector<float>& L, const std::vector<float>& R, float bpm) {
  auto& d = decks_.at(deckIdx);
  if (deckIdx<2) cancelDeckTransition();
  // A replacement invalidates queued cue gestures and never carries an
  // audition forward into the newly installed source.
  if (d.transportCueHeld) d.playing=false;
  if(d.controllerScratching){d.controllerScratching=false;d.scratching=false;d.scratchVelocity=0.f;}
  d.clearControllerNudge();
  d.transportCueFrame=0.0;
  ++d.transportCueEpoch;++d.transportRevision;d.cancelBackJump();d.clearHalfSpeed();d.backJumpGain=1.f;d.backJumpResult=0;
  d.transportCueDown=false; d.transportCueHeld=false;
  d.stream = nullptr;
  d.decodeStatus.store(PlaybackAvailability::Ready);
  d.starvedFrames=0;
  d.audioL = L;
  d.audioR = R.size()==L.size() ? R : L;
  d.playhead = 0.0;
  d.slipHead = 0.0;
  d.bpm = std::isfinite(bpm) && bpm>=40.0f && bpm<=260.0f ? bpm : 120.0f;
  d.loopEnabled = false;
  d.keyShifter.reset();
  d.echo.reset();d.padEcho.reset();
}

// Shared source-frame seek semantics. Ordinary transport keeps its existing
// clamp, decoder retry and pitch/echo discontinuity handling.
void AudioEngine::seekDeckFrame(DeckState& d,double frame) noexcept {
  d.clearControllerNudge();
  d.playhead=std::clamp(frame,0.,double(d.frames()?d.frames()-1:0));
  d.starvedFrames=0;
  if(d.stream && d.decodeStatus.load()==PlaybackAvailability::Failed)d.stream->retry();
  d.decodeStatus.store(PlaybackAvailability::Ready,std::memory_order_relaxed);
  if(d.keyLock)d.keyShifter.reset();
  d.echo.reset();
}
bool AudioEngine::backJumpDestinationReady(const DeckState& d,double target) noexcept {
  if(!std::isfinite(target)||target<0.||!d.frames()||target>=double(d.frames()-1))return false;
  if(!d.stream)return true;
  const auto frame=std::size_t(target);
  return d.stream->cachedForSeek(frame);
}

void AudioEngine::setDeckEq(std::size_t idx, float lowDb, float midDb, float highDb, bool isolator) {
  auto& d = decks_.at(idx);
  d.eqLowDb = std::clamp(lowDb, -48.0f, 12.0f);
  d.eqMidDb = std::clamp(midDb, -48.0f, 12.0f);
  d.eqHighDb = std::clamp(highDb, -48.0f, 12.0f);
  d.isolatorMode = isolator;
  d.eqLowL.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 220.0f, 0.707f, d.eqLowDb);
  d.eqLowR.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 220.0f, 0.707f, d.eqLowDb);
  d.eqMidL.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1100.0f, 0.8f, d.eqMidDb);
  d.eqMidR.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1100.0f, 0.8f, d.eqMidDb);
  d.eqHighL.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 4200.0f, 0.707f, d.eqHighDb);
  d.eqHighR.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 4200.0f, 0.707f, d.eqHighDb);
}

void AudioEngine::setDeckFilter(std::size_t idx, float filterPos) {
  auto& d = decks_.at(idx);
  d.filterPos = std::clamp(filterPos, -1.0f, 1.0f);
  const float hpFreq = 14.0f * std::pow(500.0f, std::max(0.0f, d.filterPos));
  const float lpFreq = std::min(21000.0f, static_cast<float>(sampleRate_ * 0.48)) *
                       std::pow(0.015f, std::max(0.0f, -d.filterPos));
  d.hpL.setParams(BiquadFilter::Type::HighPass, sampleRate_, hpFreq, 0.707f);
  d.hpR.setParams(BiquadFilter::Type::HighPass, sampleRate_, hpFreq, 0.707f);
  d.lpL.setParams(BiquadFilter::Type::LowPass, sampleRate_, lpFreq, 0.707f);
  d.lpR.setParams(BiquadFilter::Type::LowPass, sampleRate_, lpFreq, 0.707f);
}

void AudioEngine::syncDeckBpm(std::size_t targetIdx, std::size_t sourceIdx) {
  auto& dst = decks_.at(targetIdx);
  const auto& src = decks_.at(sourceIdx);
  if (dst.halfSpeedBusy() || src.halfSpeedBusy() || dst.bpm <= 0.0f || src.bpm <= 0.0f) return;
  const float r = (src.bpm * src.rate) / dst.bpm;
  dst.rate = std::clamp(r, 0.5f, 2.0f);
}

void AudioEngine::setDeckLoop(std::size_t idx, double startSample, double endSample, bool enabled) {
  auto& d = decks_.at(idx);
  if (endSample > startSample + 64.0) {
    d.loopStart = std::max(0.0, startSample);
    d.loopEnd = endSample;
    d.loopEnabled = enabled;
  } else {
    d.loopEnabled = false;
  }
}

void AudioEngine::setDeckScratch(std::size_t idx, bool active, float velocity) {
  auto& d = decks_.at(idx);
  if (active!=d.scratching){d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();++d.transportRevision;}
  if (active && !d.scratching) {
    d.slipHead = d.playhead;
  } else if (!active && d.scratching && d.slipMode) {
    d.playhead = d.slipHead;
  }
  d.clearControllerNudge();
  if(!active) d.controllerScratching=false;
  d.scratching = active;
  d.scratchVelocity = std::clamp(velocity, -4.0f, 4.0f);
}

bool AudioEngine::startDeckTransition(int outgoing,double seconds,double incomingFrame) noexcept {
  // Duplicate presses cannot tear down the running transition.
  if(transitionStatus_==DeckTransitionStatus::Running)return false;
  ++transitionSerial_;
  if (outgoing<0 || outgoing>1 || !std::isfinite(seconds) || seconds<=0 ||
      !std::isfinite(incomingFrame)) {transitionStatus_=DeckTransitionStatus::Failed;return false;}
  auto& from=decks_[outgoing];auto& to=decks_[outgoing^1];
  if (from.halfSpeedBusy() || to.halfSpeedBusy() || !from.playing || !from.frames() || !to.frames() || from.loopEnabled || to.loopEnabled ||
      from.reverse || to.reverse || from.scratching || to.scratching ||
      from.cuePreviewOnly || to.cuePreviewOnly || from.transportCueHeld || to.transportCueHeld || decks_[2].playing || decks_[3].playing ||
      decks_[2].scratching || decks_[3].scratching ||
      from.decodeStatus.load()==PlaybackAvailability::Failed || to.decodeStatus.load()==PlaybackAvailability::Failed)
    { transitionStatus_=DeckTransitionStatus::Failed;return false; }
  double target=to.playhead;
  if(!to.playing) {
    if(target>=double(to.frames()-1))target=0.;
    // Reject invalid alignment without modifying the cue or the paused deck.
    if(incomingFrame>=0 && incomingFrame<double(to.frames()-1) &&
       double(to.frames())-1-incomingFrame>=sampleRate_*0.1*to.rate)
      target=incomingFrame;
  }
  const double remainingFrom=(double(from.frames())-1-from.playhead)/std::max(0.1f,from.rate);
  const double remainingTo=(double(to.frames())-1-target)/std::max(0.1f,to.rate);
  const double frames=std::min({seconds*sampleRate_,remainingFrom-1.,remainingTo-1.});
  if (!std::isfinite(frames) || frames<sampleRate_*0.1) {transitionStatus_=DeckTransitionStatus::Failed;return false;}
  if(!to.playing && target!=to.playhead) {
    to.playhead=target;to.starvedFrames=0;to.decodeStatus.store(PlaybackAvailability::Ready);
    if(to.keyLock)to.keyShifter.reset();
    to.echo.reset();
  }
  transitionInitial_[outgoing]=transitionHold_?heldGain(outgoing,0):crossfadeGain(crossPos_,crossCurve_,outgoing==1);
  transitionInitial_[outgoing^1]=to.playing?(transitionHold_?heldGain(outgoing^1,0):crossfadeGain(crossPos_,crossCurve_,outgoing==0)):0.f;
  transitionHold_=false;
  transitionOutgoing_=outgoing;transitionDuration_=static_cast<std::size_t>(frames);
  transitionElapsed_=0;transitionReady_=false;transitionRecoveryRemaining_=0;
  transitionStatus_=DeckTransitionStatus::Running;to.playing=true;
  return true;
}

float AudioEngine::transitionGain(std::size_t deck,std::size_t sample) const noexcept {
  const float t=std::min(1.f,float(transitionElapsed_+(transitionReady_?sample:0))/float(transitionDuration_));
  const float angle=t*kPi*.5f;
  return deck==std::size_t(transitionOutgoing_) ? transitionInitial_[deck]*std::cos(angle)
      : transitionInitial_[deck]+(1.f-transitionInitial_[deck])*std::sin(angle);
}

float AudioEngine::heldGain(std::size_t deck,std::size_t sample) const noexcept {
  const float target=crossfadeGain(crossPos_,crossCurve_,deck==1);
  const auto remaining=transitionHoldRemaining_>sample?transitionHoldRemaining_-sample:0;
  const float t=1.f-float(remaining)/float(std::max<std::size_t>(1,transitionHoldFrames_));
  return std::lerp(transitionHeld_[deck],target,t);
}

void AudioEngine::beginTransitionSettle() noexcept {
  transitionHoldFrames_=std::max<std::size_t>(1,static_cast<std::size_t>(sampleRate_*0.02));
  transitionHoldRemaining_=transitionHoldFrames_;
  transitionHold_=true;
}

void AudioEngine::cancelDeckTransition() noexcept {
  if (transitionStatus_!=DeckTransitionStatus::Running)return;
  // Settle smoothly to one conventional fader position; never leave a hidden
  // persistent gain override that disagrees with the displayed crossfader.
  transitionHeld_={transitionGain(0,0),transitionGain(1,0)};
  const float gain=std::clamp(transitionHeld_[transitionOutgoing_],0.f,1.f);
  const float x=2.f*std::asin(gain)/kPi;
  crossPos_=transitionOutgoing_==0?1.f-x:x;crossCurve_=CrossfaderCurve::Smooth;
  beginTransitionSettle();
  transitionStatus_=DeckTransitionStatus::Cancelled;
}

void AudioEngine::setCrossfader(float pos01, CrossfaderCurve curve) {
  cancelDeckTransition();
  if(transitionHold_) {
    transitionHeld_={heldGain(0,0),heldGain(1,0)};
    beginTransitionSettle(); // latest physical/UI fader movement takes precedence
  }
  crossPos_ = std::clamp(pos01, 0.0f, 1.0f);
  crossCurve_ = curve;
}

void AudioEngine::setMasterGain(float linear) {
  masterGain_.setTarget(std::clamp(linear, 0.0f, 1.5f));
}

void AudioEngine::setMasterEq(float lowDb, float midDb, float highDb) {
  mstLowL_.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 140.0f, 0.707f, std::clamp(lowDb, -12.0f, 12.0f));
  mstLowR_.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 140.0f, 0.707f, std::clamp(lowDb, -12.0f, 12.0f));
  mstMidL_.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1000.0f, 0.8f, std::clamp(midDb, -12.0f, 12.0f));
  mstMidR_.setParams(BiquadFilter::Type::Peaking, sampleRate_, 1000.0f, 0.8f, std::clamp(midDb, -12.0f, 12.0f));
  mstHighL_.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 6000.0f, 0.707f, std::clamp(highDb, -12.0f, 12.0f));
  mstHighR_.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 6000.0f, 0.707f, std::clamp(highDb, -12.0f, 12.0f));
}

void AudioEngine::setMasterBalance(float pan) { masterBalance_.setTarget(std::clamp(pan, -1.0f, 1.0f)); }
void AudioEngine::setMasterMono(bool mono) { masterMono_ = mono; }
void AudioEngine::setMultibandEnabled(bool on) { multibandOn_ = on; }
void AudioEngine::setLimiterCeiling(float ceiling) { limiterCeiling_ = std::clamp(ceiling, 0.2f, 0.995f); }
void AudioEngine::setSplitCue(bool enabled, float cueBlend) {
  splitCue_ = enabled;
  cueBlend_ = std::clamp(cueBlend, 0.0f, 1.0f);
}

void AudioEngine::setMicEq(std::size_t idx, float hpfHz, float lowDb, float midDb, float highDb) {
  auto& m = mics_.at(idx);
  m.hpfHz = std::clamp(hpfHz, 20.0f, 300.0f);
  m.eqLowDb = std::clamp(lowDb, -18.0f, 12.0f);
  m.eqMidDb = std::clamp(midDb, -18.0f, 12.0f);
  m.eqHighDb = std::clamp(highDb, -18.0f, 12.0f);
  m.hpfL.setParams(BiquadFilter::Type::HighPass, sampleRate_, m.hpfHz, 0.707f);
  m.hpfR.setParams(BiquadFilter::Type::HighPass, sampleRate_, m.hpfHz, 0.707f);
  m.eqLowL.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 180.0f, 0.707f, m.eqLowDb);
  m.eqLowR.setParams(BiquadFilter::Type::LowShelf, sampleRate_, 180.0f, 0.707f, m.eqLowDb);
  m.eqMidL.setParams(BiquadFilter::Type::Peaking, sampleRate_, 2600.0f, 1.0f, m.eqMidDb);
  m.eqMidR.setParams(BiquadFilter::Type::Peaking, sampleRate_, 2600.0f, 1.0f, m.eqMidDb);
  m.eqHighL.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 7200.0f, 0.707f, m.eqHighDb);
  m.eqHighR.setParams(BiquadFilter::Type::HighShelf, sampleRate_, 7200.0f, 0.707f, m.eqHighDb);
}

void AudioEngine::applyMicPreset(std::size_t idx, const std::string& presetName) {
  auto& m = mics_.at(idx);
  m.rack.clear();
  // Always keep smoothed gain conservative on preset switch (no sudden volume spikes).
  m.gain.setTarget(0.55f);
  if (presetName == "Clean Voice") {
    setMicEq(idx, 85.0f, 0.0f, 1.5f, 1.5f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Professional MC") {
    setMicEq(idx, 100.0f, -1.5f, 3.5f, 2.5f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("de_esser");
    m.rack.addPlugin("vocal_enhancer");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Concert Vocals") {
    setMicEq(idx, 90.0f, 0.5f, 2.5f, 3.0f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("de_esser");
    m.rack.addPlugin("hall_reverb");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Radio Announcer") {
    setMicEq(idx, 75.0f, 4.0f, 3.0f, 2.0f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("radio_announcer");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Karaoke") {
    setMicEq(idx, 95.0f, 0.0f, 2.0f, 2.5f);
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("echo");
    m.rack.addPlugin("studio_reverb");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Podcast") {
    setMicEq(idx, 80.0f, 2.0f, 2.0f, 1.5f);
    m.rack.addPlugin("noise_reduction");
    m.rack.addPlugin("expander");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("de_esser");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Deep Voice") {
    setMicEq(idx, 60.0f, 4.5f, 1.0f, 0.0f);
    m.rack.addPlugin("deep_voice");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Live Hall") {
    setMicEq(idx, 95.0f, -1.0f, 2.0f, 2.5f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("hall_reverb");
    m.rack.addPlugin("tempo_delay");
    m.rack.addPlugin("limiter");
  } else if (presetName == "Festival Hype") {
    setMicEq(idx, 110.0f, -2.0f, 4.0f, 3.5f);
    m.rack.addPlugin("noise_gate");
    m.rack.addPlugin("compressor");
    m.rack.addPlugin("doubler");
    m.rack.addPlugin("echo");
    m.rack.addPlugin("limiter");
  } else {
    // Custom
    setMicEq(idx, 85.0f, 0.0f, 0.0f, 0.0f);
    m.rack.addPlugin("vocal_eq");
    m.rack.addPlugin("limiter");
  }
}

void AudioEngine::setTalkover(const TalkoverConfig& cfg) {
  talkover_ = cfg;
}

void AudioEngine::setEmergencyMicMute(bool mute) noexcept {
  emergencyMicMute_.store(mute, std::memory_order_relaxed);
}

void AudioEngine::setSafeMode(bool on) noexcept {
  if(on)echoResetGeneration_.fetch_add(1,std::memory_order_release);
  safeMode_.store(on, std::memory_order_relaxed);
  for (auto& m : mics_) m.rack.setSafeMode(on);
}

void AudioEngine::simulateDeviceDisconnect(bool disconnected) noexcept {
  deviceConnected_.store(!disconnected, std::memory_order_relaxed);
}

void AudioEngine::startRecording(RecordingSource src) {
  recSource_ = src;
  recWritePos_ = 0;
  recording_.store(true, std::memory_order_release);
}

void AudioEngine::stopRecording() {
  recording_.store(false, std::memory_order_release);
}

std::vector<std::uint8_t> AudioEngine::exportRecordedWav16() const {
  const std::size_t frames = recWritePos_;
  const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * 4);
  std::vector<std::uint8_t> out(44 + dataBytes, 0);
  auto putU32 = [&](std::size_t off, std::uint32_t v) {
    out[off] = static_cast<std::uint8_t>(v & 0xff);
    out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
    out[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xff);
    out[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xff);
  };
  auto putU16 = [&](std::size_t off, std::uint16_t v) {
    out[off] = static_cast<std::uint8_t>(v & 0xff);
    out[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
  };
  std::memcpy(out.data(), "RIFF", 4);
  putU32(4, 36 + dataBytes);
  std::memcpy(out.data() + 8, "WAVEfmt ", 8);
  putU32(16, 16);
  putU16(20, 1); // PCM
  putU16(22, 2); // Stereo
  const auto sr = static_cast<std::uint32_t>(sampleRate_);
  putU32(24, sr);
  putU32(28, sr * 4);
  putU16(32, 4);
  putU16(34, 16);
  std::memcpy(out.data() + 36, "data", 4);
  putU32(40, dataBytes);

  std::size_t pos = 44;
  for (std::size_t i = 0; i < frames; ++i) {
    const int16_t l = static_cast<int16_t>(std::clamp(recL_[i], -1.0f, 1.0f) * 32767.0f);
    const int16_t r = static_cast<int16_t>(std::clamp(recR_[i], -1.0f, 1.0f) * 32767.0f);
    putU16(pos, static_cast<std::uint16_t>(l));
    putU16(pos + 2, static_cast<std::uint16_t>(r));
    pos += 4;
  }
  return out;
}

float AudioEngine::crossfadeGain(float x, CrossfaderCurve curve, bool isRight) const noexcept {
  const float t = isRight ? x : (1.0f - x);
  if (curve == CrossfaderCurve::Linear) return t;
  if (curve == CrossfaderCurve::Sharp) return std::min(1.0f, t * 2.4f);
  return std::sin(t * kPi * 0.5f);
}

void AudioEngine::processDeck(std::size_t idx, float* outL, float* outR, float* pflL, float* pflR, std::size_t n) noexcept {
  auto& d = decks_[idx];
  const std::size_t len = d.frames();
  const auto resetGeneration=echoResetGeneration_.load(std::memory_order_acquire);
  if(d.echoResetGeneration!=resetGeneration){d.echoResetGeneration=resetGeneration;d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();++d.transportRevision;}
  if (!len || (!d.playing && !d.scratching)) {
    d.clearControllerNudge();
    if(!len) {d.controllerScratching=false;d.scratching=false;d.scratchVelocity=0.f;}
    d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.backJumpGain=1.f;
    d.starvedFrames=0;
    if (!len && d.playing) { d.playing=false; d.scratching=false; d.decodeStatus.store(PlaybackAvailability::EndOfStream); }
    if (d.transportCueHeld && !d.playing) {
      d.transportCueHeld=false; d.transportCueDown=false;
      d.playhead=std::clamp(d.transportCueFrame,0.,double(len?len-1:0));
      if (d.keyLock) d.keyShifter.reset();
    }
    d.peakMeter *= 0.85f;
    return;
  }


  if(d.controllerNudgeRemaining && (d.scratching || d.reverse || d.halfSpeedBusy() || d.cuePreviewOnly ||
      d.transportCueHeld || d.transportCueDown || safeMode_.load(std::memory_order_relaxed)))d.clearControllerNudge();
  const float baseStep=d.scratching ? d.scratchVelocity : (d.reverse ? -d.rate : d.rate);
  const float keyRatio=(d.keyLock && !d.scratching && std::abs(baseStep)>0.1f) ? std::clamp(1.f/std::abs(baseStep),.25f,4.f):1.f;
  const bool validLoop=d.loopEnabled && d.loopEnd>d.loopStart;

  const float xfade = crossfadeGain(crossPos_, crossCurve_, (idx % 2) == 1);
  const bool killAll = d.isolatorMode && (d.eqLowDb <= -36.0f && d.eqMidDb <= -36.0f && d.eqHighDb <= -36.0f);
  float pk = 0.0f;

  for (std::size_t i = 0; i < n; ++i) {
    if(d.halfSpeedBusy()) {
      if(d.keyLock || d.scratching || d.reverse || d.loopEnabled || d.slipMode ||
         d.transportCueDown || d.transportCueHeld || d.cuePreviewOnly ||
         safeMode_.load(std::memory_order_relaxed) ||
         echoResetGeneration_.load(std::memory_order_acquire)!=d.echoResetGeneration ||
         transitionStatus_==DeckTransitionStatus::Running) d.clearHalfSpeed();
      else {
        const float delta=float(.5/std::max(1.,sampleRate_*.030));
        const bool entering=d.halfTarget && !d.padEcho.active();
        if(entering)d.halfFactor=std::max(.5f,d.halfFactor-delta);
        else if(!d.halfTarget)d.halfFactor=std::min(1.f,d.halfFactor+delta);
        if(!d.halfTarget && d.halfFactor==1.f && d.halfExitPad>=0) {
          const int slot=d.halfExitPad;d.halfExitPad=-1;
          d.padEcho.start(slot,d.bpm,d.rate);
        }
      }
    }
    float step=baseStep*d.halfFactor;
    float sampleKeyRatio=keyRatio;
    if(d.controllerNudgeRemaining) {
      const float fade=std::min(1.f,float(d.controllerNudgeRemaining)/float(std::max<std::size_t>(1,d.controllerNudgeFadeFrames)));
      const float factor=1.f+d.controllerNudge*fade;
      step*=factor;
      if(d.keyLock) sampleKeyRatio=std::clamp(keyRatio/factor,.25f,4.f);
      if(!--d.controllerNudgeRemaining)d.clearControllerNudge();
    }
    if (d.playhead < 0.0) {
      d.playhead=0.0;
      // Reverse transport has reached the beginning. A held scratch is
      // different: it may still move forward from the clamped boundary.
      if (step<0.0f && !d.scratching && !validLoop) { d.playing=false; break; }
    }
    if (d.playhead >= static_cast<double>(len - 1) && step<0.0f) {
      d.playhead=static_cast<double>(len-1);
    } else if (d.playhead >= static_cast<double>(len - 1)) {
      if (d.loopEnabled && d.loopEnd > d.loopStart) {
        d.playhead = d.loopStart;
      } else {
        d.playing = false;
        d.decodeStatus.store(PlaybackAvailability::EndOfStream);
        break;
      }
    }

    const std::size_t i0 = static_cast<std::size_t>(d.playhead);
    const std::size_t i1 = std::min(len - 1, i0 + 1);
    const float frac = static_cast<float>(d.playhead - static_cast<double>(i0));
    float sL, sR;
    if (d.stream) {
      if (!d.stream->sample(i0, frac, sL, sR)) {
        d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.clearControllerNudge();
        if(transitionStatus_==DeckTransitionStatus::Running && idx==std::size_t(transitionOutgoing_^1))
          transitionRecoveryRemaining_=64;
        auto availability=d.stream->availability(i0);
        d.starvedFrames += n-i;
        // A slow worker may recover; never stop on a single cache miss. A
        // blocked decoder has a bounded three-second rendered-frame budget.
        if (availability!=PlaybackAvailability::EndOfStream &&
            availability!=PlaybackAvailability::Failed)
          availability=d.starvedFrames>=static_cast<std::size_t>(3*sampleRate_)
                       ? PlaybackAvailability::Failed : PlaybackAvailability::Buffering;
        d.decodeStatus.store(availability,std::memory_order_relaxed);
        if (availability==PlaybackAvailability::Failed || availability==PlaybackAvailability::EndOfStream) {
          d.playing=false;
          d.scratching=false;d.controllerScratching=false;
          d.starvedFrames=0;
        }
        break;
      }
      d.starvedFrames=0;
      d.decodeStatus.store(PlaybackAvailability::Ready,std::memory_order_relaxed);
    } else {
      sL = std::lerp(d.audioL[i0], d.audioL[i1], frac);
      sR = std::lerp(d.audioR[i0], d.audioR[i1], frac);
    }

    // Do not poison persistent DSP history with invalid decoder samples.
    sL=isFiniteSample(sL)?std::clamp(sL,-4.0f,4.0f):0.0f;
    sR=isFiniteSample(sR)?std::clamp(sR,-4.0f,4.0f):0.0f;
    if (d.slipMode && d.playing) {
      d.slipHead += d.rate;
      if (d.slipHead >= static_cast<double>(len)) d.slipHead = static_cast<double>(len - 1);
    }

    d.playhead += static_cast<double>(step);
    if (validLoop && !d.scratching) {
      if (step > 0.0f && d.playhead >= d.loopEnd) d.playhead = d.loopStart + std::fmod(d.playhead - d.loopStart, d.loopEnd - d.loopStart);
      if (step < 0.0f && d.playhead < d.loopStart) {
        const double span=d.loopEnd-d.loopStart;
        d.playhead=d.loopStart+std::fmod(std::fmod(d.playhead-d.loopStart,span)+span,span);
      }
    }

    const bool reverseEnd=step<0.0f && d.playhead<0.0 && !d.scratching && !validLoop;

    if (d.keyLock && !d.scratching) {
      float kL = 0.0f, kR = 0.0f;
      d.keyShifter.processSample(sL, sR, sampleKeyRatio, kL, kR);
      sL = kL; sR = kR;
    }

    const float trim = d.trim.next();
    sL *= trim; sR *= trim;

    if (!safeMode_.load(std::memory_order_relaxed)) {
      if (killAll) {
        sL = 0.0f; sR = 0.0f;
      } else {
        sL = d.eqHighL.process(d.eqMidL.process(d.eqLowL.process(sL)));
        sR = d.eqHighR.process(d.eqMidR.process(d.eqLowR.process(sR)));
        sL = d.lpL.process(d.hpL.process(sL));
        sR = d.lpR.process(d.hpR.process(sR));
      }
    }

    // Both echoes receive the same dry post-EQ signal; neither captures
    // the other's repeats. Off therefore cannot leave cross-fed tails.
    const float echoDryL=sL,echoDryR=sR;
    // Deck echo before ordinary PFL/fader. Preview, all-kill, scratch,
    // and Safe Mode bypass and discard every delayed sample immediately.
    if((d.fxSend>0.f || d.echo.active()) && !d.cuePreviewOnly && !d.scratching && !killAll && !safeMode_.load(std::memory_order_relaxed))
      d.echo.process(d.fxSend,sL,sR);
    else d.echo.reset();
    if(d.padEcho.active() && !d.cuePreviewOnly && !d.transportCueHeld && !d.scratching && !d.reverse && !d.loopEnabled && !d.slipMode && !killAll && transitionStatus_!=DeckTransitionStatus::Running && !safeMode_.load(std::memory_order_relaxed)) {
      float beatL=echoDryL,beatR=echoDryR;
      d.padEcho.process(beatL,beatR);
      sL+=beatL-echoDryL;sR+=beatR-echoDryR;
    } else d.padEcho.reset();

    // A one-shot Back2b fades both audible and PFL paths down before
    // relocating. Ordinary seeks are unchanged when this gain is unity.
    if(d.backJumpPending && (safeMode_.load(std::memory_order_relaxed) ||
        echoResetGeneration_.load(std::memory_order_acquire)!=d.echoResetGeneration ||
        !d.playing || d.scratching || d.reverse || d.slipMode || d.loopEnabled ||
        d.transportCueDown || d.transportCueHeld || d.cuePreviewOnly ||
        transitionStatus_==DeckTransitionStatus::Running))d.cancelBackJump();
    if(d.backJumpPending || d.backJumpGain<1.f){
      const float jumpStep=float(1./std::max(1.,sampleRate_*.012));
      d.backJumpGain=std::clamp(d.backJumpGain+(d.backJumpPending?-jumpStep:jumpStep),0.f,1.f);
      sL*=d.backJumpGain;sR*=d.backJumpGain;
      if(d.backJumpPending && d.backJumpGain<=0.f){
        const double target=d.playhead-d.backJumpDistance;
        d.backJumpPending=false;
        if(backJumpDestinationReady(d,target)){
          seekDeckFrame(d,target);d.padEcho.reset();++d.transportRevision;++d.backJumpSerial;d.backJumpResult=2;
        } else d.backJumpResult=4; // Leave old transport untouched, fade back in.
      }
    }

    // True Pre-Fader Listen (PFL) & hard master-isolated transition preview.
    if (d.pfl || d.cuePreviewOnly) {
      pflL[i] += sL;
      pflR[i] += sR;
    }
    const float vol = d.cuePreviewOnly ? 0.0f : d.volume.next();
    sL *= vol; sR *= vol;
    pk = std::max(pk, std::max(std::abs(sL), std::abs(sR)));

    float gain=transitionStatus_==DeckTransitionStatus::Running && idx<2
        ? transitionGain(idx,i) : transitionHold_ && idx<2 ? heldGain(idx,i) : xfade;
    // A returning stream is ramped from silence rather than reappearing at
    // the full target gain. Missing source samples themselves cannot be restored.
    if(transitionStatus_==DeckTransitionStatus::Running && idx==std::size_t(transitionOutgoing_^1) &&
       transitionRecoveryRemaining_) {
      gain*=float(64-transitionRecoveryRemaining_)/64;
      --transitionRecoveryRemaining_;
    }
    outL[i] += sL * gain;
    outR[i] += sR * gain;
    if (reverseEnd) { d.playhead=0.0; d.playing=false; break; }
  }
  if (d.transportCueHeld && !d.playing) {
    d.transportCueHeld=false; d.transportCueDown=false;
    d.playhead=std::clamp(d.transportCueFrame,0.,double(len?len-1:0));
    if (d.keyLock) d.keyShifter.reset();
  }
  if(!d.playing && !d.scratching){d.clearControllerNudge();d.echo.reset();d.padEcho.reset();d.cancelBackJump();d.clearHalfSpeed();d.backJumpGain=1.f;}
  d.peakMeter = pk;
}

void AudioEngine::processMics(const float* const* micIn, std::size_t micChannels, float* micL, float* micR, float* pflL, float* pflR, std::size_t n) noexcept {
  std::fill(micL, micL + n, 0.0f);
  std::fill(micR, micR + n, 0.0f);
  if (!micIn || micChannels == 0 || emergencyMicMute_.load(std::memory_order_relaxed)) {
    for (auto& m : mics_) { m.inputPeak = 0.0f; m.outputPeak = 0.0f; }
    return;
  }

  bool anySolo = false;
  for (std::size_t c = 0; c < std::min(kMaxMics, micChannels); ++c) {
    if (mics_[c].solo) anySolo = true;
  }

  const bool safe = safeMode_.load(std::memory_order_relaxed);
  for (std::size_t c = 0; c < std::min(kMaxMics, micChannels); ++c) {
    auto& m = mics_[c];
    const float* src = micIn[c];
    if (!src || m.mute || (anySolo && !m.solo)) {
      m.inputPeak = 0.0f; m.outputPeak = 0.0f;
      continue;
    }

    float inPk = 0.0f, outPk = 0.0f;
    m.inputClipped = false;
    m.suddenSpike = false;

    for (std::size_t i = 0; i < n; ++i) {
      const float raw = src[i];
      const float a = std::abs(raw);
      if (a > inPk) inPk = a;
      if (a >= 0.99f) m.inputClipped = true;
      if (a > 0.85f && m.inputPeak < 0.2f) m.suddenSpike = true;

      const float g = m.gain.next();
      float s = raw * g;
      // Microphones NEVER pass through deck tempo or scratch processors.
      s = m.hpfL.process(s);
      if (!safe) {
        s = m.eqHighL.process(m.eqMidL.process(m.eqLowL.process(s)));
        s = m.feedback.processSample(s);
      }
      bufMicTmpL_[i] = s;
      bufMicTmpR_[i] = s;
    }

    // Dry snapshot before plugin rack
    if (!safe && m.rack.count() > 0) {
      std::memcpy(bufDeckL_.data(), bufMicTmpL_.data(), n * sizeof(float));
      std::memcpy(bufDeckR_.data(), bufMicTmpR_.data(), n * sizeof(float));
      m.rack.process(bufMicTmpL_.data(), bufMicTmpR_.data(), n);
      for (std::size_t i = 0; i < n; ++i) {
        const float w = m.dryWet.next();
        bufMicTmpL_[i] = bufDeckL_[i] * (1.0f - w) + bufMicTmpL_[i] * w;
        bufMicTmpR_[i] = bufDeckR_[i] * (1.0f - w) + bufMicTmpR_[i] * w;
      }
    }

    for (std::size_t i = 0; i < n; ++i) {
      const float pan = m.pan.next();
      const float gL = std::cos((pan + 1.0f) * kPi * 0.25f);
      const float gR = std::sin((pan + 1.0f) * kPi * 0.25f);
      const float oL = std::clamp(bufMicTmpL_[i] * gL, -0.98f, 0.98f);
      const float oR = std::clamp(bufMicTmpR_[i] * gR, -0.98f, 0.98f);
      outPk = std::max(outPk, std::max(std::abs(oL), std::abs(oR)));
      if (m.pfl || m.monitorEnabled) {
        pflL[i] += oL;
        pflR[i] += oR;
      }
      if (m.routeToMaster) {
        micL[i] += oL;
        micR[i] += oR;
      }
    }

    m.inputPeak = inPk;
    m.outputPeak = outPk;
  }
}

void AudioEngine::process(
    const float* const* micIn,
    std::size_t micChannels,
    const float* samplerL,
    const float* samplerR,
    const float* auxL,
    const float* auxR,
    EngineOutputs& out,
    std::size_t numFrames) noexcept {
  const auto t0 = std::chrono::steady_clock::now();
  const std::size_t n = std::min(numFrames, maxBlockSize_);

  if (!deviceConnected_.load(std::memory_order_relaxed)) {
    underruns_.fetch_add(1, std::memory_order_relaxed);
    if (out.masterL) std::fill(out.masterL, out.masterL + n, 0.0f);
    if (out.masterR) std::fill(out.masterR, out.masterR + n, 0.0f);
    if (out.headphoneL) std::fill(out.headphoneL, out.headphoneL + n, 0.0f);
    if (out.headphoneR) std::fill(out.headphoneR, out.headphoneR + n, 0.0f);
    return;
  }

  std::fill(bufMusicL_.begin(), bufMusicL_.begin() + n, 0.0f);
  std::fill(bufMusicR_.begin(), bufMusicR_.begin() + n, 0.0f);
  std::fill(bufPflL_.begin(), bufPflL_.begin() + n, 0.0f);
  std::fill(bufPflR_.begin(), bufPflR_.begin() + n, 0.0f);

  // 1. Mix all 4 decks into music bus + PFL bus
  for (std::size_t d = 0; d < kMaxDecks; ++d) {
    processDeck(d, bufMusicL_.data(), bufMusicR_.data(), bufPflL_.data(), bufPflR_.data(), n);
  }

  if(transitionHold_) {
    transitionHoldRemaining_=transitionHoldRemaining_>n?transitionHoldRemaining_-n:0;
    if(!transitionHoldRemaining_)transitionHold_=false;
  }
  if (transitionStatus_==DeckTransitionStatus::Running) {
    auto& from=decks_[transitionOutgoing_];auto& to=decks_[transitionOutgoing_^1];
    // Commit exactly the gain progress already rendered, even if incoming
    // starved in that block. Do not roll back across the next block boundary.
    if(transitionReady_) transitionElapsed_=std::min(transitionDuration_,transitionElapsed_+n);
    transitionReady_=to.decodeStatus.load()==PlaybackAvailability::Ready;
    if (to.decodeStatus.load()==PlaybackAvailability::Failed || !to.playing) {
      cancelDeckTransition();
      if(from.playing)crossPos_=float(transitionOutgoing_); // short settle restores surviving deck
      transitionStatus_=DeckTransitionStatus::Failed;
    } else {
      const float g=std::clamp(transitionGain(transitionOutgoing_,0),0.f,1.f);
      const float x=2.f*std::asin(g)/kPi;
      crossPos_=transitionOutgoing_==0?1.f-x:x;
      // Outgoing EOF while target buffers is not success. Wait for actual
      // target samples and complete the remaining gain ramp, even in silence.
      if(transitionReady_ && !transitionRecoveryRemaining_ && transitionElapsed_>=transitionDuration_) {
        from.playing=false;crossPos_=float(transitionOutgoing_^1);
        crossCurve_=CrossfaderCurve::Smooth;transitionHold_=false;transitionStatus_=DeckTransitionStatus::Completed;
      }
    }
  }

  // Add sampler and auxiliary inputs to music bus
  if (samplerL) {
    const float* sR = samplerR ? samplerR : samplerL;
    for (std::size_t i = 0; i < n; ++i) {
      bufMusicL_[i] += samplerL[i];
      bufMusicR_[i] += sR[i];
    }
  }
  if (auxL) {
    const float* aR = auxR ? auxR : auxL;
    for (std::size_t i = 0; i < n; ++i) {
      bufMusicL_[i] += auxL[i];
      bufMusicR_[i] += aR[i];
    }
  }

  // 2. Process dedicated microphone channels (completely independent of deck tempo/scratch)
  processMics(micIn, micChannels, bufMicL_.data(), bufMicR_.data(), bufPflL_.data(), bufPflR_.data(), n);

  // 3. Intelligent Talkover (music-only sidechain ducking driven by microphone bus)
  const float talkThresh = dbToLinear(talkover_.sensitivityDb);
  const float duckTarget = dbToLinear(std::clamp(talkover_.depthDb, -30.0f, 0.0f));
  const float attCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(talkover_.attackMs * 0.001 * sampleRate_)));
  const float relCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(talkover_.releaseMs * 0.001 * sampleRate_)));
  const std::size_t holdLimit = static_cast<std::size_t>(std::max(0.0f, talkover_.holdMs) * 0.001 * sampleRate_);

  for (std::size_t i = 0; i < n; ++i) {
    if (talkover_.enabled && !talkover_.manualOverride && !emergencyMicMute_.load(std::memory_order_relaxed)) {
      const float mLevel = std::max(std::abs(bufMicL_[i]), std::abs(bufMicR_[i]));
      talkoverEnv_ = talkoverEnv_ * 0.985f + mLevel * 0.015f;
      if (talkoverEnv_ >= talkThresh) {
        talkoverHoldSamples_ = holdLimit;
        talkoverGain_ += attCoeff * (duckTarget - talkoverGain_);
      } else if (talkoverHoldSamples_ > 0) {
        --talkoverHoldSamples_;
      } else {
        talkoverGain_ += relCoeff * (1.0f - talkoverGain_);
      }
      if (talkover_.frequencySelective) {
        const float duckAmount = 1.0f - talkoverGain_;
        bufMusicL_[i] = bufMusicL_[i] * (1.0f - duckAmount * 0.55f) + talkDuckMidL_.process(bufMusicL_[i]) * (duckAmount * 0.55f);
        bufMusicR_[i] = bufMusicR_[i] * (1.0f - duckAmount * 0.55f) + talkDuckMidR_.process(bufMusicR_[i]) * (duckAmount * 0.55f);
      } else {
        bufMusicL_[i] *= talkoverGain_;
        bufMusicR_[i] *= talkoverGain_;
      }
    } else {
      talkoverGain_ += relCoeff * (1.0f - talkoverGain_);
      bufMusicL_[i] *= talkoverGain_;
      bufMusicR_[i] *= talkoverGain_;
    }
  }

  // Expose separated music & mic stem buses when requested
  if (out.musicBusL && out.musicBusR) {
    std::memcpy(out.musicBusL, bufMusicL_.data(), n * sizeof(float));
    std::memcpy(out.musicBusR, bufMusicR_.data(), n * sizeof(float));
  }
  if (out.micBusL && out.micBusR) {
    std::memcpy(out.micBusL, bufMicL_.data(), n * sizeof(float));
    std::memcpy(out.micBusR, bufMicR_.data(), n * sizeof(float));
  }

  // 4. Sum Music + Mic into Master bus + Master EQ, Balance, Mono, Optional Multiband, Limiter
  const bool safe = safeMode_.load(std::memory_order_relaxed);
  float rawPeakBlock = 0.0f;
  bool clippedNow = false;

  for (std::size_t i = 0; i < n; ++i) {
    float L = bufMusicL_[i] + bufMicL_[i];
    float R = bufMusicR_[i] + bufMicR_[i];

    const float mg = masterGain_.next();
    L *= mg; R *= mg;

    if (!safe) {
      L = mstHighL_.process(mstMidL_.process(mstLowL_.process(L)));
      R = mstHighR_.process(mstMidR_.process(mstLowR_.process(R)));

      if (multibandOn_) {
        const float lLo = mbLowL_.process(L), rLo = mbLowR_.process(R);
        const float lHi = mbHighL_.process(L), rHi = mbHighR_.process(R);
        const float lMd = L - lLo - lHi, rMd = R - rLo - rHi;
        auto gentleComp = [](float a, float b, float& env, float thresh) noexcept {
          const float p = std::max(std::abs(a), std::abs(b));
          env = env * 0.992f + p * 0.008f;
          return env > thresh ? (thresh + (env - thresh) * 0.5f) / std::max(1e-5f, env) : 1.0f;
        };
        const float gLo = gentleComp(lLo, rLo, mbEnvLow_, 0.55f);
        const float gMd = gentleComp(lMd, rMd, mbEnvMid_, 0.55f);
        const float gHi = gentleComp(lHi, rHi, mbEnvHigh_, 0.45f);
        L = lLo * gLo + lMd * gMd + lHi * gHi;
        R = rLo * gLo + rMd * gMd + rHi * gHi;
      }
    }

    const float bal = masterBalance_.next();
    L *= std::min(1.0f, 1.0f - bal);
    R *= std::min(1.0f, 1.0f + bal);

    if (masterMono_) {
      const float m = 0.5f * (L + R);
      L = m; R = m;
    }

    const float rp = std::max(std::abs(L), std::abs(R));
    if (rp > rawPeakBlock) rawPeakBlock = rp;
    if (rp > limiterCeiling_) {
      clippedNow = true;
      // Soft-knee limiting + hard safety ceiling
      const float scale = limiterCeiling_ / rp;
      L *= scale;
      R *= scale;
    }

    if (out.masterL && out.masterR) {
      out.masterL[i] = L;
      out.masterR[i] = R;
    }

    // Independent Booth & Stage outputs ONLY populated when hardware supports them
    if (caps_.supportsIndependentBoothBus() && out.boothL && out.boothR) {
      out.boothL[i] = L;
      out.boothR[i] = R;
    }
    if (caps_.supportsStageMonitorBus() && out.stageL && out.stageR) {
      out.stageL[i] = bufMicL_[i] + bufMusicL_[i] * 0.65f;
      out.stageR[i] = bufMicR_[i] + bufMusicR_[i] * 0.65f;
    }

    // Headphone bus (dedicated physical bus when >= 4 outputs, or mono Split Cue on 2ch hardware)
    if (out.headphoneL && out.headphoneR) {
      if (caps_.supportsIndependentHeadphoneBus()) {
        out.headphoneL[i] = bufPflL_[i] * (1.0f - cueBlend_) + L * cueBlend_;
        out.headphoneR[i] = bufPflR_[i] * (1.0f - cueBlend_) + R * cueBlend_;
      } else if (splitCue_) {
        const float mstMono = 0.5f * (L + R);
        const float cueMono = 0.5f * (bufPflL_[i] + bufPflR_[i]);
        out.headphoneL[i] = mstMono;
        out.headphoneR[i] = cueMono * (1.0f - cueBlend_) + mstMono * cueBlend_;
      } else {
        out.headphoneL[i] = L;
        out.headphoneR[i] = R;
      }
    }

    // Non-blocking recording capture
    if (recording_.load(std::memory_order_relaxed) && recWritePos_ < recL_.size()) {
      if (recSource_ == RecordingSource::MusicOnly) {
        recL_[recWritePos_] = bufMusicL_[i];
        recR_[recWritePos_] = bufMusicR_[i];
      } else if (recSource_ == RecordingSource::MicOnly) {
        recL_[recWritePos_] = bufMicL_[i];
        recR_[recWritePos_] = bufMicR_[i];
      } else {
        recL_[recWritePos_] = L;
        recR_[recWritePos_] = R;
      }
      ++recWritePos_;
    }
  }

  if (clippedNow) clippingEvents_.fetch_add(1, std::memory_order_relaxed);
  lastLimiterGr_ = rawPeakBlock > limiterCeiling_
                     ? std::min(1.0f, (rawPeakBlock - limiterCeiling_) / rawPeakBlock)
                     : 0.0f;

  if (out.masterL && out.masterR) {
    masterMeter_.processBlock(out.masterL, out.masterR, n);
  }

  const auto t1 = std::chrono::steady_clock::now();
  const double elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
  const double budgetMs = (static_cast<double>(n) / sampleRate_) * 1000.0;
  lastProcessMs_ = elapsedMs;
  if (elapsedMs > peakProcessMs_) peakProcessMs_ = elapsedMs;
  if (elapsedMs > budgetMs) overruns_.fetch_add(1, std::memory_order_relaxed);
}

AudioDiagnostics AudioEngine::diagnostics() const noexcept {
  AudioDiagnostics d;
  d.backend = caps_.backend;
  d.sampleRate = sampleRate_;
  d.bufferSize = maxBlockSize_;
  d.estimatedLatencyMs = (static_cast<double>(maxBlockSize_) / sampleRate_) * 1000.0;
  d.lastProcessMs = lastProcessMs_;
  d.peakProcessMs = peakProcessMs_;
  d.dspLoadPercent = d.estimatedLatencyMs > 0.0 ? (lastProcessMs_ / d.estimatedLatencyMs) * 100.0 : 0.0;
  d.underruns = underruns_.load(std::memory_order_relaxed);
  d.overruns = overruns_.load(std::memory_order_relaxed);
  d.clippingEvents = clippingEvents_.load(std::memory_order_relaxed);
  for (const auto& m : mics_) {
    d.activePlugins += m.rack.count();
    d.totalPluginLatencySamples += m.rack.totalLatencySamples();
  }
  d.masterPeak = masterMeter_.peak();
  d.masterTruePeak = masterMeter_.truePeak();
  d.masterRms = masterMeter_.rms();
  d.masterLufs = masterMeter_.lufs();
  d.limiterGainReduction = lastLimiterGr_;
  d.headroomDb = std::max(0.0f, -linearToDb(std::max(1e-5f, d.masterPeak)));
  d.deviceConnected = deviceConnected_.load(std::memory_order_relaxed);
  d.safeMode = safeMode_.load(std::memory_order_relaxed);
  d.emergencyMicMute = emergencyMicMute_.load(std::memory_order_relaxed);
  d.recording = recording_.load(std::memory_order_relaxed);
  d.recordedFrames = recWritePos_;
  return d;
}

} // namespace djfila
