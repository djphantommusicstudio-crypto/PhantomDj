#include "studio_backend.hpp"
#include <QFileInfo>
#include <QSet>
#include <cmath>

namespace djfila {
void StudioBackend::endAutomix(const QString& reason) {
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

bool StudioBackend::startPlaylistMix(const QVariantList& rows) {
  if (automix_) return true;
  auto reject=[this](const QString& message) {
    mixStatus_=message;
    emit problem(message);
    emit changed();
    return false;
  };
  if (concertMode_ || controlsLocked_) return reject("Enable Automix in unlocked DJ Mode.");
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
  if(outgoing.decodeStatus==PlaybackAvailability::Failed || incoming.decodeStatus==PlaybackAvailability::Failed) {
    endAutomix("Automix paused: a deck could not be decoded.");return;
  }
  if (outgoing.frames()==0 || incoming.frames()==0) return;
  const double end=double(outgoing.frames());
  const double fadeFrames=std::clamp(8*60*48000./std::max(40.f,outgoing.bpm),48000.,8.*48000);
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
