#include "studio_backend.hpp"
#include "android_saf.hpp"

#include <QClipboard>
#include <QFileInfo>
#include "local_music_discovery.hpp"
#include <QDir>
#include <QGuiApplication>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace djfila {

void StudioBackend::attachRecovery(SessionRecovery* recovery) {
  if (!recovery || recovery_) return;
  recovery_=recovery;
  if (!recovery_->begin()) recoveryStatus_=QStringLiteral("Private recovery storage unavailable. Retrying.");
  if (recovery_->pending()) {
    const auto reason=PlatformAudioSession::previousExitReason(
      recovery_->previousPid(),recovery_->previousStarted());
    recovery_->setExitReason(reason);
    recoveryAnrPending_=reason.startsWith(QStringLiteral("application not responding"));
    recoveryStatus_=recovery_->readable()
      ? QStringLiteral("Previous session ended unexpectedly. Restore explicitly or keep the checkpoint for later.")
      : QStringLiteral("The previous checkpoint could not be read. It has not been changed.");
  }
  recoveryCheckpointClock_.start();
  auto* timer=new QTimer(this);
  timer->setInterval(500);
  connect(timer,&QTimer::timeout,this,&StudioBackend::pollRecovery);
  timer->start();
  connect(qGuiApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
    if (state==Qt::ApplicationSuspended || state==Qt::ApplicationHidden) checkpointRecovery();
  });
}

QVariantList StudioBackend::recoveryDecks() const {
  QVariantList out;
  const auto snapshot=audioIo_.engineSnapshot();
  for (int id=0;id<4;++id) {
    const auto& deck=snapshot.decks[std::size_t(id)];
    const auto& path=deckMeta_[std::size_t(id)].path;
    if (path.isEmpty() || !QDir::isAbsolutePath(path) || path.size()>4096 || !deck.frames() ||
        double(deck.frames())>1.0e12 || !std::isfinite(deck.playhead) || !std::isfinite(deck.rate)) continue;
    out.append(QVariantMap{{"id",id},{"path",path},{"count",qlonglong(deck.frames())},
      {"frame",std::clamp(deck.playhead,0.,double(deck.frames()-1))},
      {"rate",std::clamp(double(deck.rate),0.5,2.)},{"keyLock",deck.keyLock}});
  }
  return out;
}

QVariantMap StudioBackend::recoveryDiagnostics() const {
  auto out=diagnosticsMap();
  out.insert("lastTempoDeck",recoveryLastTempoDeck_);
  out.insert("lastTempoRate",recoveryLastTempoRate_);
  // SessionRecovery admits only its fixed list of finite telemetry numbers.
  return out;
}

void StudioBackend::checkpointRecovery() {
  if (!recovery_ || recovery_->pending()) return;
  const bool wasAvailable=recovery_->available();
  recovery_->scheduleCheckpoint(recoveryDecks(),recoveryDiagnostics());
  if (wasAvailable!=recovery_->available()) emit recoveryChanged();
}

QVariantMap StudioBackend::recoveryInfo() const {
  if (!recovery_) return {{"pending",false},{"busy",false},{"canRestore",false},
    {"available",false},{"report",QString()},{"status",QString()}};
  return {{"pending",recovery_->pending()},{"busy",recoveryRestoring_},
    {"canRestore",recovery_->pending() && recovery_->readable() && !recovery_->pendingDecks().isEmpty()},
    {"available",recovery_->available()},{"report",recovery_->report()+(recoveryAnrSummary_.isEmpty()?QString():QStringLiteral("\n")+recoveryAnrSummary_)},{"status",recoveryStatus_}};
}

bool StudioBackend::restoreRecovery() {
  if (!recovery_ || !recovery_->pending() || !recovery_->readable() || recoveryRestoring_) return false;
  const auto entries=recovery_->pendingDecks();
  if (entries.isEmpty()) return false;
  auto reject=[this](const QString& detail) {
    recoveryStatus_=detail; emit recoveryChanged(); return false;
  };
  const auto snap=audioIo_.engineSnapshot();
  for (const auto& d:snap.decks) if (d.playing || d.cuePreviewOnly)
    return reject(QStringLiteral("Pause all decks and preview before restoring."));
  if (audioIo_.hasPendingControls()) return reject(QStringLiteral("Wait for pending controls before restoring."));
  if (recorder_.status().active || audioSource_ || automix_ || linkClientRequested_ ||
      (link_.status().value("role")==QLatin1String("host") || link_.status().value("role")==QLatin1String("client")))
    return reject(QStringLiteral("Stop recording, microphones, Automix and Phantom Link before restoring."));
  // Missing media is not permission to discard or overwrite a useful checkpoint.
  // Check all entries first, so obvious failures leave the current decks untouched.
  for (const auto& row:entries) {
    const auto d=row.toMap();
    const QString path=d.value("path").toString();
    bool available=QFileInfo(path).isFile();
    if (!available) {
      for (const auto& item:library_) {
        const auto entry=item.toMap();
        if (entry.value("path").toString()!=path) continue;
        available=QFileInfo(entry.value("localCopy").toString()).isFile() ||
            (entry.value("sourceKind").toString()==QLatin1String("mediastore") &&
             musicPermissionState()==1 && entry.value("exists",false).toBool());
        break;
      }
    }
    if (!available)
      return reject(QStringLiteral("A saved track is unavailable. The original checkpoint is still retained."));
  }
  recoveryRestoring_=true;
  recoveryOpening_=true;
  recoveryFailed_=false;
  recoveryWaiting_.fill(false);
  recoveryApplied_.fill(false);
  recoveryClock_.start();
  recoveryStatus_=QStringLiteral("Restoring tracks paused, with neutral tempo and Key Lock off…");
  for (const auto& row:entries) {
    const auto d=row.toMap();
    const int id=d.value("id").toInt();
    recoveryGeneration_[id]=generation_[id].load()+1;
    recoveryTargets_[id]=d.value("frame").toDouble();
    recoveryWaiting_[id]=true;
    if (!openTrack(id,d.value("path").toString())) {
      recoveryWaiting_[id]=false;
      recoveryFailed_=true;
    }
  }
  recoveryOpening_=false;
  emit recoveryChanged();
  return true;
}

void StudioBackend::recoveryLoaded(int id,unsigned gen,bool ok) {
  if (!recoveryRestoring_ || !recoveryWaiting_[id] || recoveryGeneration_[id]!=gen) return;
  recoveryWaiting_[id]=false;
  if (!ok) { recoveryFailed_=true; return; }
  const auto frames=sources_[id] ? sources_[id]->frames() : 0;
  if (!frames) { recoveryFailed_=true; return; }
  const auto target=std::clamp(recoveryTargets_[id],0.,double(frames-1));
  recoveryTargets_[id]=target;
  // Never restore the transport into playback. Seek only after the corresponding
  // generation loaded. Leave all performance/remote/microphone routes inactive.
  const bool applied=submitControl({AudioControlOp::PauseRelease,id}) &&
      submitControl({AudioControlOp::Rate,id,1.0}) &&
      submitControl({AudioControlOp::KeyLock,id,0,0,0,0,false}) &&
      submitControl({AudioControlOp::Reverse,id,0,0,0,0,false}) &&
      submitControl({AudioControlOp::Slip,id,0,0,0,0,false}) &&
      submitControl({AudioControlOp::Pfl,id,0,0,0,0,false}) &&
      submitControl({AudioControlOp::LoopSet,id,0,0,0,0,false}) &&
      submitControl({AudioControlOp::SeekFrame,id,target});
  recoveryApplied_[id]=applied;
  if (!applied) recoveryFailed_=true;
}

void StudioBackend::pollRecovery() {
  if (!recovery_) return;
  if (recoveryAnrPending_) {
    const auto summary=PlatformAudioSession::previousAnrSummary();
    if (!summary.isEmpty()) {
      recoveryAnrSummary_=summary.left(4096);
      recoveryAnrPending_=false;
      emit recoveryChanged();
    }
  }
  if (!recoveryRestoring_) {
    if (recoveryCheckpointClock_.elapsed()>=2000) {
      recoveryCheckpointClock_.restart();
      checkpointRecovery();
    }
    return;
  }
  if (recoveryClock_.elapsed()>30000 || recoveryFailed_) {
    cancelRecoveryRestore();
    recoveryStatus_=QStringLiteral("Restore did not finish. The original checkpoint is still retained.");
    emit recoveryChanged();
    return;
  }
  for (int id=0;id<4;++id) {
    if ((recoveryWaiting_[id] || recoveryApplied_[id]) &&
        generation_[id].load()!=recoveryGeneration_[id]) {
      cancelRecoveryRestore();
      return;
    }
    if (recoveryWaiting_[id]) return;
  }
  const auto snap=audioIo_.engineSnapshot();
  for (int id=0;id<4;++id) if (recoveryApplied_[id]) {
    const auto& d=snap.decks[std::size_t(id)];
    if (!d.frames() || d.playing || d.keyLock || d.pfl || d.reverse || d.loopEnabled ||
        std::abs(d.rate-1.)>0.0001 || std::abs(d.playhead-recoveryTargets_[id])>1.) return;
  }
  if (audioIo_.hasPendingControls()) return;
  // Only clear the original when successful application (not merely queueing)
  // has been observed and the replacement checkpoint is durably committed.
  recoveryRestoring_=false;
  recoveryApplied_.fill(false);
  if (recovery_->resolve(recoveryDecks(),recoveryDiagnostics()))
    recoveryStatus_=QStringLiteral("Tracks restored paused. Press Play when ready.");
  else recoveryStatus_=QStringLiteral("Tracks restored, but checkpoint could not be updated. Original retained.");
  emit recoveryChanged();
}

void StudioBackend::cancelRecoveryRestore() {
  if (!recoveryRestoring_) return;
  for (int id=0;id<4;++id) {
    if (recoveryWaiting_[id] && generation_[id].load()==recoveryGeneration_[id]) ++generation_[id];
  }
  recoveryRestoring_=false;
  recoveryOpening_=false;
  recoveryWaiting_.fill(false);
  recoveryApplied_.fill(false);
  recoveryStatus_=QStringLiteral("Restore cancelled. Original checkpoint retained.");
  emit recoveryChanged();
}

bool StudioBackend::discardRecovery() {
  if (!recovery_ || !recovery_->pending()) return false;
  cancelRecoveryRestore();
  const bool ok=recovery_->resolve(recoveryDecks(),recoveryDiagnostics());
  recoveryStatus_=ok ? QStringLiteral("Checkpoint discarded. Local recovery report retained.")
                     : QStringLiteral("Could not discard checkpoint. Original retained.");
  emit recoveryChanged();
  return ok;
}

bool StudioBackend::copyRecoveryReport() {
  if (!recovery_ || recovery_->report().isEmpty() || !QGuiApplication::clipboard()) return false;
  QGuiApplication::clipboard()->setText(recovery_->report()+(recoveryAnrSummary_.isEmpty()?QString():QStringLiteral("\n")+recoveryAnrSummary_));
  return true;
}

} // namespace djfila

