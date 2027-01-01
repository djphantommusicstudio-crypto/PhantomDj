#include "studio_backend.hpp"
#include <QFileInfo>
#include <QSet>
#include <cmath>
#include <utility>

namespace djfila {
void StudioBackend::endAutomix(const QString& reason) {
  const bool oneShot=std::exchange(oneShotTransition_,false);
  automix_=false;
  if(oneShot) {transitionSettlePending_=true;submitControl({AudioControlOp::TransitionCancel});}
  if (mixLoading_>=0) ++generation_[mixLoading_];
  mixLoading_=-1;
  mixDeck_=-1;
  mixStartFrame_=-1;
  mixQueue_.clear();
  automix_=false;
  smart_.interruptForManualTakeover();
  mixStatus_=reason;
  emit changed();
}

bool StudioBackend::startDeckTransition() {
  if (automix_) return false;
  auto reject=[this](const QString& reason){mixStatus_=reason;emit problem(reason);emit changed();return false;};
  if (concertMode_ || controlsLocked_ || previewDeck_>=0 ||
      linkClientRequested_ || link_.status().value("role")==QLatin1String("client"))
    return reject("Automate requires unlocked local DJ Mode, with private preview closed.");
  const auto s=audioIo_.engineSnapshot();
  const auto& a=s.decks[0];const auto& b=s.decks[1];
  if(a.halfSpeedBusy() || b.halfSpeedBusy())return reject("Use FX Off on both decks before Automate.");
  if ((!a.playing && !b.playing) || !a.frames() || !b.frames() || s.decks[2].playing || s.decks[3].playing)
    return reject("Load both decks A and B, and start one before Automate.");
  const int from=(a.playing && b.playing)?(s.crossfade<=0.5f?0:1):(a.playing?0:1);
  const auto& outgoing=s.decks[from];const auto& incoming=s.decks[from^1];
  if (outgoing.loopEnabled || incoming.loopEnabled || outgoing.reverse || incoming.reverse ||
      outgoing.scratching || incoming.scratching || outgoing.cuePreviewOnly || incoming.cuePreviewOnly ||
      outgoing.decodeStatus==PlaybackAvailability::Failed || incoming.decodeStatus==PlaybackAvailability::Failed)
    return reject("Exit loops, scratch, reverse, or failed playback before Automate.");
  if(!ensurePlatformAudioForPlayback())return false;
  // Only manually confirmed beat grids with nearly matching effective tempos
  // are trusted for alignment. Do not change either deck's pitch or speed.
  const auto& x=deckMeta_[from].smart;const auto& y=deckMeta_[from^1].smart;
  double seek=-1.,seconds=4.;
  bool aligned=!incoming.playing && x.manualOverride && y.manualOverride && !x.isVariableTempo && !y.isVariableTempo &&
      hasKnownTempo(x) && hasKnownTempo(y) && std::abs(x.bpm*outgoing.rate-y.bpm*incoming.rate)<0.5;
  if(aligned) {
    const auto phase=[](double v,double beat){return std::fmod(std::fmod(v,beat)+beat,beat)/beat;};
    const double oldPhase=phase(outgoing.playhead/48000.-x.beatOffsetSec,60./x.bpm);
    const double newPhase=phase(incoming.playhead/48000.-y.beatOffsetSec,60./y.bpm);
    const double delta=std::fmod(oldPhase-newPhase+1.,1.)*60./y.bpm*48000.;
    if(std::isfinite(delta) && incoming.playhead+delta+0.5*48000.*incoming.rate<double(incoming.frames()-1)) {
      seek=incoming.playhead+delta;
      seconds=std::clamp(8*60./(x.bpm*outgoing.rate),2.,8.);
    } else aligned=false;
  }
  transitionSerialExpected_=s.transitionSerial+1;
  if(!submitControl({AudioControlOp::TransitionStart,from,seconds,seek}))return false;
  transitionSettlePending_=false;oneShotTransition_=true;automix_=true;mixDeck_=from;
  mixStatus_=aligned?"Automate: confirmed beat grid":"Automate: smooth fade";
  if(!incoming.playing && incoming.stream)updateTrack(deckMeta_[from^1].path,"play",true);
  emit changed();return true;
}

bool StudioBackend::startPlaylistMix(const QVariantList& rows) {
  if (automix_) return true;
  auto reject=[this](const QString& message) {
    mixStatus_=message;
    emit problem(message);
    emit changed();
    return false;
  };
  if (concertMode_ || controlsLocked_) return reject("Enable Automix in unlocked DJ Mode.");
  if(deckSnapshot(0).halfSpeedBusy() || deckSnapshot(1).halfSpeedBusy())return reject("Use FX Off on both decks before Automix.");
  const bool playingA=deckSnapshot(0).playing,playingB=deckSnapshot(1).playing;
  if (playingA==playingB || deckSnapshot(2).playing || deckSnapshot(3).playing)
    return reject("Start one deck on A or B and pause the other decks.");
  int current=playingA ? 0 : 1;
  if (deckSnapshot(current).loopEnabled || deckSnapshot(current).reverse ||
      deckSnapshot(current).scratching) return reject("Exit the loop, reverse or scratch before Automix.");
  const auto active=deckMeta_[current].path;
  QStringList paths;
  QSet<QString> seen;
  for (const auto& row:rows) {
    const auto entry=row.toMap();
    auto path=entry.value("path").toString();
    const bool available=(entry.value("sourceKind").toString()==QLatin1String("mediastore") && entry.value("exists",false).toBool()) ||
        QFileInfo(entry.value("localCopy").toString()).isFile() ||
        (!path.startsWith("content://") && QFileInfo(path).isFile());
    if (path.isEmpty() || seen.contains(path) || !available) continue;
    paths.append(path);
    seen.insert(path);
  }
  if (int position=paths.indexOf(active); position>=0) paths=paths.mid(position+1);
  if (paths.isEmpty()) return reject("Place another available track after the playing track.");
  mixQueue_=paths;
  mixDeck_=current;
  mixStartFrame_=-1;
  mixLoading_=-1;
  smart_.setMode(SmartMode::Automatic);
  automix_=true;
  mixStatus_="Preparing next track";
  emit changed();
  return true;
}

void StudioBackend::tickAutomix() {
  if(transitionSettlePending_ && !automix_ && !audioIo_.hasPendingControls()) {
    const auto s=audioIo_.engineSnapshot();
    if(s.transitionStatus!=AudioEngine::DeckTransitionStatus::Running) {
      mixerValues_[0]=s.crossfade;curveIdx_=s.curve;transitionSettlePending_=false;emit changed();
    }
  }
  if(oneShotTransition_ && automix_) {
    const auto s=audioIo_.engineSnapshot();
    if(s.transitionSerial<transitionSerialExpected_)return;
    mixerValues_[0]=s.crossfade;
    using Status=AudioEngine::DeckTransitionStatus;
    if(s.transitionStatus==Status::Completed || s.transitionStatus==Status::Failed || s.transitionStatus==Status::Cancelled) {
      const bool done=s.transitionStatus==Status::Completed;
      curveIdx_=s.curve;
      const bool failed=s.transitionStatus==Status::Failed;
      oneShotTransition_=false;endAutomix(done?"Transition complete":failed?"Transition stopped: incoming deck unavailable":"Manual takeover");
      if(failed)emit problem(mixStatus_);
    } else {
      if(s.transitionStatus==Status::Running && s.decks[mixDeck_^1].decodeStatus==PlaybackAvailability::Buffering)
        mixStatus_=s.decks[mixDeck_].playing?"Automate: waiting for incoming audio":"Outgoing ended: waiting for incoming audio";
      emit changed();
    }
    return;
  }
  if (!automix_ || !smart_.canAutomate() || mixDeck_<0 || mixLoading_>=0) return;
  const int next=mixDeck_^1;
  const auto target=mixQueue_.value(0);
  if (target.isEmpty()) { endAutomix("Queue finished"); return; }
  if (deckMeta_[next].path!=target) {
    mixLoading_=next;
    mixInternalLoad_=true;
    const bool accepted=openTrack(next,target);
    mixInternalLoad_=false;
    if (!accepted) endAutomix("Queued file unavailable");
    return;
  }
  const auto snap=audioIo_.engineSnapshot();
  const auto& outgoing=snap.decks[mixDeck_];
  const auto& incoming=snap.decks[next];
  if(outgoing.halfSpeedBusy() || incoming.halfSpeedBusy()){endAutomix("Use FX Off before Automix.");return;}
  if(outgoing.decodeStatus==PlaybackAvailability::Failed || incoming.decodeStatus==PlaybackAvailability::Failed) {
    endAutomix("Automix paused: a deck could not be decoded.");return;
  }
  if (outgoing.frames()==0 || incoming.frames()==0) return;
  const double end=double(outgoing.frames());
  const auto& timing=deckMeta_[mixDeck_].smart;
  // Unknown BPM is not the engine's numerical fallback: use a bounded
  // four-second smooth fade instead of claiming eight beats of a fake grid.
  const double fadeSec=hasKnownTempo(timing) ? 8*60./timing.bpm : 4.;
  const double fadeFrames=std::clamp(fadeSec*48000.,48000.,8.*48000);
  const double start=std::max(0.,end-std::min({fadeFrames,end*0.5,incoming.frames()*0.5}));
  const bool shouldStart=mixStartFrame_<0 && outgoing.playhead>=start;
  if (shouldStart) {
    if(!submitControl({AudioControlOp::PlayFrom,next,0.})){endAutomix("Audio controls overloaded");return;}
    mixStartFrame_=outgoing.playhead;
    mixNextFrame_=0;
  }
  bool finished=false;
  const float initial=float(mixDeck_);
  float position=initial;
  if (mixStartFrame_>=0) {
    const double span=std::max(1.,end-mixStartFrame_-1);
    const double progress=std::clamp(std::min(outgoing.playhead-mixStartFrame_,
        (incoming.playhead-mixNextFrame_)*outgoing.rate/std::max(0.1f,incoming.rate))/span,0.,1.);
    position=float(initial+(float(next)-initial)*progress);
    if ((!outgoing.playing || progress>=1.) && incoming.playhead>mixNextFrame_) {
      position=float(next);
      submitControl({AudioControlOp::PauseRelease,mixDeck_});
      finished=true;
    }
  }
  submitControl({AudioControlOp::Crossfade,0,position,double(curveIdx_)});
  mixerValues_[0]=position;
  if (shouldStart) { updateTrack(target,"play",true); mixStatus_="Transition in progress"; }
  else if (mixStartFrame_<0) mixStatus_="Next track ready";
  if (finished) {
    mixQueue_.removeFirst();
    mixDeck_=next;
    mixStartFrame_=-1;
    if (mixQueue_.isEmpty()) { endAutomix("Queue finished"); return; }
    mixStatus_="Preparing next track";
  }
  if (finished || shouldStart) emit changed();
}
}
