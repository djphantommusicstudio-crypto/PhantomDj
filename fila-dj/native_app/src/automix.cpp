#include "studio_backend.hpp"
#include <QFileInfo>
#include <QHash>
#include <QGuiApplication>
#include <algorithm>
#include <QSet>
#include <cmath>
#include <utility>

namespace djfila {
void StudioBackend::endAutomix(const QString& reason) {
  if (ghostTransition_) {
    ghostTransition_=false;
    stopGhostMix(QStringLiteral("Ghost Mix off: ")+reason);
  }
  const bool oneShot=std::exchange(oneShotTransition_,false);
  automix_=false;
  if(oneShot) {transitionSettlePending_=true;submitControl({AudioControlOp::TransitionCancel});}
  if (mixLoading_>=0) ++generation_[mixLoading_];
  mixLoading_=-1;
  mixDeck_=-1;
  mixStartFrame_=-1;
  mixQueue_.clear();
  automix_=false;
  if (!ghostEnabled_) smart_.interruptForManualTakeover();
  mixStatus_=reason;
  emit changed();
}

bool StudioBackend::startDeckTransition() {
  if (automix_) return false;
  if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: manual Automate"));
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
  if (ghostEnabled_) stopGhostMix(QStringLiteral("Ghost Mix off: playlist Automix"));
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
  if (ghostTransition_ && !ghostContextSafe())
    stopGhostMix(QStringLiteral("Ghost Mix off: unavailable in current mode"));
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
      if (ghostTransition_ && done) {
        // Only a deck retired by an uninterrupted Ghost transition may be
        // automatically replaced next time. Manual preloads are protected.
        if (mixDeck_>=0 && mixDeck_<2) {
          ghostRetiredPath_[mixDeck_]=deckMeta_[mixDeck_].path;
          ghostRetiredGeneration_[mixDeck_]=generation_[mixDeck_].load();
          if (!deckMeta_[mixDeck_^1].path.isEmpty())
            ghostPlayed_.insert(deckMeta_[mixDeck_^1].path);
        }
        ghostTransition_=false;
        ghostFrom_=-1;ghostFromPath_.clear();ghostTargetPath_.clear();
        ghostQuietClock_.restart();
        setGhostStatus(QStringLiteral("Ghost Mix armed: transition complete"));
      }
      oneShotTransition_=false;endAutomix(done?"Transition complete":failed?"Transition stopped: incoming deck unavailable":"Manual takeover");
      if(failed)emit problem(mixStatus_);
    } else {
      if(s.transitionStatus==Status::Running && s.decks[mixDeck_^1].decodeStatus==PlaybackAvailability::Buffering) {
        mixStatus_=s.decks[mixDeck_].playing?"Automate: waiting for incoming audio":"Outgoing ended: waiting for incoming audio";
        if (ghostTransition_) setGhostStatus(QStringLiteral("Ghost Mix: waiting for incoming audio"));
      } else if (ghostTransition_) setGhostStatus(QStringLiteral("Ghost Mix: smooth transition"));
      emit changed();
    }
    return;
  }
  if (!automix_) { tickGhostMix(); return; }
  if (!smart_.canAutomate() || mixDeck_<0 || mixLoading_>=0) return;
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
namespace {
constexpr double kGhostSourceRate=48000.;
constexpr double kGhostPrepareBars=12.;
constexpr double kGhostStartBars=8.;
constexpr qint64 kGhostInactivityMs=8000;
constexpr double kGhostMinFadeSeconds=3.;
bool ghostTrackSafe(const RealtimeDeckSnapshot& d) {
  return !d.loopEnabled && !d.reverse && !d.scratching && !d.slipMode &&
      !d.transportCueDown && !d.transportCueHeld && !d.cuePreviewOnly &&
      !d.halfSpeedBusy() && !d.backJumpPending && d.fxSlot<0 && d.fxPendingSlot<0 &&
      d.decodeStatus!=PlaybackAvailability::Failed;
}
bool ghostTempoFits(const SmartAnalysisResult& a,double rateA,
                    const SmartAnalysisResult& b,double rateB) {
  if (!hasKnownTempo(a) || !hasKnownTempo(b) ||
      a.isVariableTempo || b.isVariableTempo) return false;
  const double x=a.bpm*rateA,y=b.bpm*rateB;
  return std::isfinite(x) && std::isfinite(y) && x>0 &&
      std::abs(y-x)<=x*.08;
}
}
bool StudioBackend::ghostContextSafe() const {
  return !safeMode() && !controlsLocked_ && !concertMode_ && !stageView_ &&
      !platformBackground_ && !recoveryRestoring_ && previewDeck_<0 &&
      !recorder_.active() && !linkClientRequested_ &&
      link_.status().value("role")!=QLatin1String("client");
}
bool StudioBackend::ghostTrackPending(int id) const {
  return openTrackPendingGeneration_[id] &&
      openTrackPendingGeneration_[id]==generation_[id].load();
}
bool StudioBackend::ghostFromUnchanged() const {
  return ghostFrom_>=0 && ghostFrom_<2 &&
      generation_[ghostFrom_].load()==ghostFromGeneration_ &&
      deckMeta_[ghostFrom_].path==ghostFromPath_;
}
bool StudioBackend::ghostTransportSafe(const RealtimeEngineSnapshot& s,int from) const {
  if (from<0 || from>1) return false;
  const auto& a=s.decks[from];const auto& b=s.decks[from^1];
  // A muted/sidelined deck is not an unattended audible master. Never
  // seize the fader from two playing decks or private headphone monitoring.
  const bool audible=from==0 ? s.crossfade<=.60f : s.crossfade>=.40f;
  return a.playing && a.frames() && !b.playing && audible &&
      a.volume>.05f && b.volume>.05f && a.trim>.05f && b.trim>.05f &&
      s.masterGain>.05f && !b.pfl && ghostTrackSafe(a) && ghostTrackSafe(b) &&
      a.decodeStatus==PlaybackAvailability::Ready && !ghostTrackPending(from) &&
      !s.decks[2].playing && !s.decks[3].playing &&
      !s.decks[2].scratching && !s.decks[3].scratching &&
      !s.decks[2].transportCueHeld && !s.decks[3].transportCueHeld;
}
bool StudioBackend::ghostCompatible(int from,int to,const RealtimeEngineSnapshot& s) const {
  return ghostTempoFits(deckMeta_[from].smart,s.decks[from].rate,
      deckMeta_[to].smart,s.decks[to].rate);
}
void StudioBackend::setGhostStatus(const QString& status) {
  if (ghostStatus_==status) return;
  ghostStatus_=status;emit ghostMixChanged();
}
bool StudioBackend::setGhostMix(bool enabled) {
  if (!enabled) {
    stopGhostMix(QStringLiteral("Ghost Mix off"));
    return true;
  }
  if (ghostEnabled_) return true;
  if (automix_ || transitionSettlePending_ || !ghostContextSafe()) {
    setGhostStatus(QStringLiteral("Ghost Mix unavailable: exit other performance workflows first"));
    emit problem(ghostStatus_);
    return false;
  }
  ++ghostToken_;
  ghostEnabled_=true;ghostQuietClock_.start();
  ghostPlayed_.clear();
  ghostRetiredPath_.fill(QString());
  setGhostStatus(QStringLiteral("Ghost Mix armed: waiting for one playing deck"));
  return true;
}
void StudioBackend::stopGhostMix(const QString& reason) {
  const bool wasEnabled=ghostEnabled_;
  ++ghostToken_; // revoke any queued worker result
  ghostEnabled_=false;ghostChoosing_=false;
  if (ghostLoadDeck_>=0 && ghostTrackPending(ghostLoadDeck_) &&
      generation_[ghostLoadDeck_].load()==ghostLoadGeneration_) {
    ++generation_[ghostLoadDeck_]; // existing media worker supersession contract
  }
  ghostLoadDeck_=-1;ghostFrom_=-1;ghostFromPath_.clear();ghostTargetPath_.clear();
  ghostRetiredPath_.fill(QString());ghostPlayed_.clear();
  const bool wasTransition=std::exchange(ghostTransition_,false);
  if (wasTransition && automix_) endAutomix(reason);
  setGhostStatus(reason);
  if (wasEnabled) emit ghostMixChanged();
}
void StudioBackend::ghostManualActivity() {
  if (!ghostEnabled_) return;
  // Do not seize or replace a deck once a DJ begins working it. Cancel
  // pending preparation, or let the existing render-owned takeover settle.
  if (ghostFrom_>=0 || ghostTransition_) {
    stopGhostMix(QStringLiteral("Ghost Mix off: manual takeover"));
  } else {
    ghostQuietClock_.restart();ghostRetiredPath_.fill(QString());
  }
}
bool StudioBackend::ghostMayInstallTrack(int id,unsigned gen) const {
  if (ghostLoadDeck_!=id || ghostLoadGeneration_!=gen) return true;
  const auto s=audioIo_.engineSnapshot();
  return ghostEnabled_ && ghostContextSafe() && ghostFromUnchanged() &&
      ghostTransportSafe(s,ghostFrom_) && !audioIo_.hasPendingControls();
}
void StudioBackend::ghostTrackLoaded(int id,unsigned gen,bool ok) {
  if (ghostLoadDeck_!=id || ghostLoadGeneration_!=gen) return;
  ghostLoadDeck_=-1;
  if (!ok) {
    stopGhostMix(QStringLiteral("Ghost Mix off: next track unavailable"));
    emit problem(ghostStatus_);
  } else {
    setGhostStatus(QStringLiteral("Ghost Mix: next track prepared"));
  }
}
void StudioBackend::chooseGhostTrack(int from,int to,const RealtimeEngineSnapshot& s) {
  ghostChoosing_=true;
  setGhostStatus(QStringLiteral("Ghost Mix: finding compatible local track"));
  const auto token=ghostToken_;
  auto active=deckMeta_[from].smart;
  // Ranking uses the effective outgoing tempo relative to the standby deck's
  // current rate. Ghost never modifies either rate or asserts beat alignment.
  const double incomingRate=std::max(.1f,s.decks[to].rate);
  const double effectiveBpm=active.bpm*s.decks[from].rate;
  const double remainingWall=(double(s.decks[from].frames())-1.-s.decks[from].playhead)/
      (kGhostSourceRate*std::max(.1f,s.decks[from].rate));
  const double neededWall=std::min(32.,std::min(remainingWall,8.*240./effectiveBpm)-.25)+2.;
  active.bpm=effectiveBpm/incomingRate;
  auto skip=ghostPlayed_;
  skip.unite(dismissedRecs_);
  for (const auto& deck:deckMeta_) if (!deck.path.isEmpty()) skip.insert(deck.path);
  const auto catalog=library_;
  // Analysis-cache query, ranking and file metadata checks stay off UI/render
  // threads. One bounded candidate-file verification pass per outro.
  pool_.start([this,token,active,skip,catalog,to,incomingRate,neededWall] {
    const auto recs=SmartEngine::recommendNextTracks(active,smart_.listCachedTracks());
    QHash<QString,QVariantMap> indexed;
    for (const auto& item:catalog) {
      const auto row=item.toMap();
      indexed.insert(row.value("path").toString(),row);
    }
    QString target;int checked=0;
    for (const auto& r:recs) {
      const auto path=QString::fromStdString(r.track.trackId);
      if (path.isEmpty() || skip.contains(path) || !hasKnownTempo(r.track) ||
          std::abs(r.track.bpm-active.bpm)>active.bpm*.08) continue;
      const auto row=indexed.value(path);
      if (row.isEmpty() || !row.value("exists",false).toBool()) continue;
      if (++checked>8) break;
      const QString copy=row.value("localCopy").toString();
      const bool useCopy=QFileInfo(copy).isFile();
      const bool discovered=!useCopy && row.value("sourceKind").toString()==QLatin1String("mediastore");
      const QFileInfo media(useCopy?copy:path);
      if (!discovered && !media.isFile()) continue;
      const QString signature=discovered
          ? QStringLiteral("preview8-")+row.value("indexSignature").toString()
          : QString("preview8-%1-%2").arg(media.size()).arg(media.lastModified().toMSecsSinceEpoch());
      if (signature!=QString::fromStdString(r.track.signature)) continue;
      // listCachedTracks is intentionally a lean ranking projection. Verify
      // full analysis evidence, including variable tempo and duration, only
      // for the bounded shortlisted files.
      SmartAnalysisResult detail;
      if (!smart_.loadCached(r.track.trackId,signature.toStdString(),detail) ||
          !hasKnownTempo(detail) || detail.isVariableTempo ||
          !std::isfinite(detail.durationSec) || detail.durationSec/incomingRate<neededWall ||
          std::abs(detail.bpm-active.bpm)>active.bpm*.08) continue;
      target=path;break;
    }
    QMetaObject::invokeMethod(this,[this,token,target,to] {
      if (token!=ghostToken_ || !ghostEnabled_ || !ghostChoosing_) return;
      ghostChoosing_=false;
      const auto snap=audioIo_.engineSnapshot();
      const bool retired=to>=0 && to<2 && !ghostRetiredPath_[to].isEmpty() &&
          ghostRetiredPath_[to]==deckMeta_[to].path &&
          ghostRetiredGeneration_[to]==generation_[to].load();
      if (!ghostContextSafe() || !ghostFromUnchanged() || !ghostTransportSafe(snap,ghostFrom_) ||
          ghostTrackPending(to) || audioIo_.hasPendingControls() ||
          (snap.decks[to].frames() && !retired)) {
        stopGhostMix(QStringLiteral("Ghost Mix off: deck changed during preparation"));
        return;
      }
      const auto& outgoing=snap.decks[ghostFrom_];
      const double wall=(double(outgoing.frames())-1.-outgoing.playhead)/
          (kGhostSourceRate*std::max(.1f,outgoing.rate));
      if (target.isEmpty() || dismissedRecs_.contains(target) || ghostPlayed_.contains(target) ||
          wall<kGhostMinFadeSeconds) {
        stopGhostMix((target.isEmpty() || dismissedRecs_.contains(target) || ghostPlayed_.contains(target)) ? QStringLiteral("Ghost Mix off: no compatible analyzed track")
                                     : QStringLiteral("Ghost Mix off: insufficient time to prepare"));
        emit problem(ghostStatus_);return;
      }
      ghostInternalLoad_=true;
      const bool accepted=openTrack(to,target);
      ghostInternalLoad_=false;
      if (!accepted) {
        stopGhostMix(QStringLiteral("Ghost Mix off: next track unavailable"));
        return;
      }
      ghostLoadDeck_=to;ghostLoadGeneration_=generation_[to].load();
      ghostTargetPath_=target;ghostRetiredPath_[to].clear();
      setGhostStatus(QStringLiteral("Ghost Mix: loading next track"));
    },Qt::QueuedConnection);
  });
}
void StudioBackend::tickGhostMix() {
  if (!ghostEnabled_) return;
  if (!ghostContextSafe()) {
    stopGhostMix(QStringLiteral("Ghost Mix off: unavailable in current mode"));return;
  }
  const auto s=audioIo_.engineSnapshot();
  const int from=s.decks[0].playing==s.decks[1].playing ? -1 : (s.decks[0].playing?0:1);
  if (from<0 || !ghostTransportSafe(s,from)) {
    if (ghostFrom_>=0) stopGhostMix(QStringLiteral("Ghost Mix off: playback changed"));
    else setGhostStatus(QStringLiteral("Ghost Mix armed: waiting for one safe playing deck"));
    return;
  }
  if (QGuiApplication::platformName()!=QLatin1String("offscreen") && !outputActive()) {
    stopGhostMix(QStringLiteral("Ghost Mix off: audio output unavailable"));return;
  }
  const int to=from^1;
  const auto& outgoing=s.decks[from];const auto& incoming=s.decks[to];
  const auto& timing=deckMeta_[from].smart;
  if (!hasKnownTempo(timing) || timing.isVariableTempo) {
    if (ghostFrom_>=0) stopGhostMix(QStringLiteral("Ghost Mix off: outgoing tempo changed"));
    else setGhostStatus(QStringLiteral("Ghost Mix armed: waiting for reliable BPM"));
    return;
  }
  const double remaining=(double(outgoing.frames())-1.-outgoing.playhead)/kGhostSourceRate;
  const double bars=remaining*timing.bpm/240.; // 4-beat bars; estimates, never a phase claim
  const double wall=remaining/std::max(.1f,outgoing.rate);
  if (ghostFrom_>=0 && (!ghostFromUnchanged() || ghostFrom_!=from || bars>kGhostPrepareBars+.25)) {
    stopGhostMix(QStringLiteral("Ghost Mix off: outgoing track changed"));return;
  }
  if (bars>kGhostPrepareBars || ghostQuietClock_.elapsed()<kGhostInactivityMs) {
    setGhostStatus(QStringLiteral("Ghost Mix armed: watching for an unattended outro"));return;
  }
  if (wall<kGhostMinFadeSeconds) {
    stopGhostMix(QStringLiteral("Ghost Mix off: too little time for a safe transition"));
    emit problem(ghostStatus_);return;
  }
  if (ghostFrom_<0) {
    if (ghostTrackPending(to) || audioIo_.hasPendingControls()) return;
    ghostFrom_=from;ghostFromPath_=deckMeta_[from].path;ghostFromGeneration_=generation_[from].load();
    if (!ghostFromPath_.isEmpty()) ghostPlayed_.insert(ghostFromPath_);
    const bool retired=!ghostRetiredPath_[to].isEmpty() &&
        ghostRetiredPath_[to]==deckMeta_[to].path &&
        ghostRetiredGeneration_[to]==generation_[to].load();
    if (incoming.frames() && !retired) {
      // The DJ's already loaded paused standby takes precedence over ranked
      // library candidates, but never rewind/replace it without consent.
      if ((!deckMeta_[to].path.isEmpty() && ghostPlayed_.contains(deckMeta_[to].path)) ||
          !ghostCompatible(from,to,s)) {
        stopGhostMix(QStringLiteral("Ghost Mix off: standby deck is occupied or incompatible"));
        emit problem(ghostStatus_);return;
      }
      ghostTargetPath_=deckMeta_[to].path;
      setGhostStatus(QStringLiteral("Ghost Mix: using selected standby deck"));
    } else {
      chooseGhostTrack(from,to,s);return;
    }
  }
  if (ghostChoosing_ || ghostLoadDeck_>=0 || bars>kGhostStartBars ||
      audioIo_.hasPendingControls()) return;
  if (ghostTrackPending(to) || deckMeta_[to].path!=ghostTargetPath_ ||
      !incoming.frames() || !ghostCompatible(from,to,s) ||
      incoming.decodeStatus!=PlaybackAvailability::Ready) {
    stopGhostMix(QStringLiteral("Ghost Mix off: standby deck not ready or incompatible"));
    emit problem(ghostStatus_);return;
  }
  const double seconds=std::min(32.,wall-.25);
  const double incomingWall=(double(incoming.frames())-1.-incoming.playhead)/
      (kGhostSourceRate*std::max(.1f,incoming.rate));
  if (incomingWall<seconds+2.) {
    stopGhostMix(QStringLiteral("Ghost Mix off: standby track has too little music remaining"));
    emit problem(ghostStatus_);return;
  }
  // Existing render owner performs the actual equal-power crossfade and
  // pauses the outgoing deck only on completion. No phase seeking or guessed
  // Key Lock compensation; start from the incoming DJ-selected position.
  transitionSerialExpected_=s.transitionSerial+1;
  if (!submitControl({AudioControlOp::TransitionStart,from,seconds,-1.})) {
    stopGhostMix(QStringLiteral("Ghost Mix off: transition unavailable"));return;
  }
  ghostTransition_=true;transitionSettlePending_=false;
  oneShotTransition_=true;automix_=true;mixDeck_=from;
  mixStatus_=QStringLiteral("Ghost Mix: smooth transition");
  setGhostStatus(mixStatus_);
  if (incoming.stream) updateTrack(deckMeta_[to].path,"play",true);
  emit changed();
}

}
