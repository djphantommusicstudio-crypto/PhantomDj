#include "studio_backend.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QMetaObject>
#include <QStandardPaths>
#include <QUrl>
#include <QTimer>
#ifdef Q_OS_ANDROID
#include <QJniEnvironment>
#include <QJniObject>
#endif

#include <algorithm>
#include <cmath>

namespace djfila {

namespace {
constexpr qsizetype kMaxMidiProfileBytes=1024*1024;

// Only a user-selected local file or Android SAF document is eligible.
// Qt's Android content URI file engine uses the OS-granted provider access;
// no storage permission or guessed filesystem path is needed.
QString midiDocumentPath(const QUrl& url) {
  if (url.isLocalFile()) return url.toLocalFile();
#ifdef Q_OS_ANDROID
  if (url.scheme()==QLatin1String("content") && !url.host().isEmpty())
    return url.toString(QUrl::FullyEncoded);
#endif
  return {};
}

bool writeMidiDocument(const QString& path,bool local,const QByteArray& bytes) {
  if (path.isEmpty() || bytes.isEmpty() || bytes.size()>kMaxMidiProfileBytes) return false;
  if (local) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
  }
#ifdef Q_OS_ANDROID
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly|QIODevice::Truncate) ||
      file.write(bytes)!=bytes.size() || !file.flush()) return false;
  file.close();
  return file.error()==QFileDevice::NoError;
#else
  return false;
#endif
}

QByteArray readMidiDocument(const QString& path) {
  if (path.isEmpty()) return {};
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size()>kMaxMidiProfileBytes) return {};
  QByteArray bytes;
  char buffer[16384];
  while (true) {
    const auto n=file.read(buffer,sizeof(buffer));
    if (n<0 || bytes.size()+n>kMaxMidiProfileBytes) return {};
    if (!n) break;
    bytes.append(buffer,n);
  }
  if (file.error()!=QFileDevice::NoError) return {};
  return bytes;
}

// Reject malformed/wrong-shaped files before the existing merging parser can
// change profile metadata or install a partially decoded mapping.
bool validMidiProfile(const QByteArray& bytes) {
  QJsonParseError error;
  const auto json=QJsonDocument::fromJson(bytes,&error);
  if (error.error!=QJsonParseError::NoError || !json.isObject()) return false;
  const auto mappings=json.object().value(QStringLiteral("mappings"));
  if (!mappings.isArray() || mappings.toArray().isEmpty()) return false;
  for (const auto& item:mappings.toArray()) {
    if (!item.isObject()) return false;
    const auto map=item.toObject();
    if (!map.value(QStringLiteral("midiKey")).isString() ||
        map.value(QStringLiteral("midiKey")).toString().isEmpty() ||
        !map.value(QStringLiteral("target")).isString() ||
        map.value(QStringLiteral("target")).toString().isEmpty()) return false;
  }
  return true;
}

#ifdef Q_OS_ANDROID
constexpr auto kAndroidMidiBridge="org/filadj/studio/PhantomMidiBridge";

QVariantMap androidMidiState() {
  const auto json=QJniObject::callStaticObjectMethod(
      kAndroidMidiBridge,"snapshot","()Ljava/lang/String;");
  if (json.isValid()) {
    const auto parsed=QJsonDocument::fromJson(json.toString().toUtf8());
    if (parsed.isObject()) return parsed.toVariant().toMap();
  }
  return QVariantMap{{"available",false},{"inputs",QVariantList{}},{"outputs",QVariantList{}},
                     {"inputError",QStringLiteral("Android MIDI service unavailable.")}};
}
#endif

int parseDeckPrefix(const QString& target, QString& restOut) {
  if (target.startsWith(QLatin1String("deckA."))) { restOut = target.mid(6); return 0; }
  if (target.startsWith(QLatin1String("deckB."))) { restOut = target.mid(6); return 1; }
  if (target.startsWith(QLatin1String("deckC."))) { restOut = target.mid(6); return 2; }
  if (target.startsWith(QLatin1String("deckD."))) { restOut = target.mid(6); return 3; }
  return -1;
}

} // namespace

QString StudioBackend::midiProfilePath() const {
  QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  dir.mkpath(QStringLiteral("."));
  return dir.filePath(QStringLiteral("phantom_midi_profile.json"));
}

void StudioBackend::initMidi() {
  const QString path = midiProfilePath();
  if (QFileInfo::exists(path)) {
    midi_.loadProfileFromFile(path.toStdString());
  }

  for(int d=0;d<4;++d) {
    auto* idle=new QTimer(this);
    idle->setTimerType(Qt::PreciseTimer);idle->setSingleShot(true);idle->setInterval(45);
    midiVciScratchIdle_[d]=idle;
    connect(idle,&QTimer::timeout,this,[this,d] {
      if(!midiVciScratchActive_[d])return;
      if(!midiVciLocalAllowed()) {releaseMidiVciDeck(d);return;}
      // A stationary finger holds the record at zero speed; it does not
      // release the touch or keep advancing at the last movement's velocity.
      submitControl({AudioControlOp::ControllerScratch,d,0.,double(midiVciScratchEpoch_[d]),0,0,true});
    });
    auto* bend=new QTimer(this);
    bend->setTimerType(Qt::PreciseTimer);bend->setInterval(30);
    midiVciBendTimer_[d]=bend;
    connect(bend,&QTimer::timeout,this,[this,d]{tickMidiVciBend(d);});
  }

  midi_.setControlCallback([this](const MidiControlEvent& ev) {
    // Dispatch onto Qt object thread; hardware packets have already left
    // the WinMM callback by the time they reach this callback.
    QMetaObject::invokeMethod(this, [this, ev]() {
      handleMidiControl(ev);
    }, Qt::AutoConnection);
  });

  midi_.setLearnCallback([this](const MidiMappingEntry&) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    QMetaObject::invokeMethod(this, [this]() {
      emit midiUpdated();
    }, Qt::AutoConnection);
  });

  // Keep MIDI packet delivery immediate; coalesce monitor UI reloads so a
  // fader stream does not force a full model rebuild on every hardware packet.
  auto* monitorRefresh=new QTimer(this);
  monitorRefresh->setSingleShot(true);
  monitorRefresh->setInterval(50);
  connect(monitorRefresh,&QTimer::timeout,this,&StudioBackend::midiUpdated);
  midi_.setMonitorCallback([this,monitorRefresh](const MidiMessage&) {
    QMetaObject::invokeMethod(this, [monitorRefresh]() {
      if (!monitorRefresh->isActive()) monitorRefresh->start();
    }, Qt::AutoConnection);
  });
#ifdef Q_OS_WIN
  // Native WinMM callbacks only queue packets; drain on the owning Qt thread.
  auto* inputPoll=new QTimer(this);
  inputPoll->setTimerType(Qt::PreciseTimer);
  connect(inputPoll,&QTimer::timeout,this,[this] {
    if(midi_.pollHardwareInput())releaseMidiJogs();
  });
  inputPoll->start(4);

  auto* devicePoll=new QTimer(this);
  connect(devicePoll,&QTimer::timeout,this,[this] {
    const auto before=midiStatus();
    midi_.refreshDevices();
    if (before!=midiStatus()) {
      if (before.value("inputConnected").toBool() && !midi_.hasOpenInput()) {
        releaseMidiJogs();
        midiAutoAttempted_=false;
      }
      emit midiUpdated();
    }
    maybeAutoConnectKnownMidi();
  });
  devicePoll->start(1000);
  maybeAutoConnectKnownMidi();
#elif defined(Q_OS_ANDROID)
  QJniObject::callStaticMethod<jboolean>(kAndroidMidiBridge,"initialize","()Z");
  midiAndroidState_=androidMidiState();
  midi_.setPlatformSendCallback([](uint8_t status,uint8_t data1,uint8_t data2) {
    return QJniObject::callStaticMethod<jboolean>(kAndroidMidiBridge,"sendShort","(III)Z",
        static_cast<jint>(status),static_cast<jint>(data1),static_cast<jint>(data2))==JNI_TRUE;
  });

  auto* inputPoll=new QTimer(this);
  inputPoll->setTimerType(Qt::PreciseTimer);
  connect(inputPoll,&QTimer::timeout,this,[this] {
    if (!midiAndroidState_.value("inputConnected").toBool() &&
        !midiAndroidState_.value("inputOpening").toBool()) return;
    const auto packets=QJniObject::callStaticObjectMethod(kAndroidMidiBridge,"drainInput","()[I");
    if (!packets.isValid()) return;
    QJniEnvironment env;
    const auto array=packets.object<jintArray>();
    if (!array) return;
    const auto n=std::min<jsize>(env->GetArrayLength(array),256);
    if (n<=0) return;
    std::array<jint,256> bytes{};
    env->GetIntArrayRegion(array,0,n,bytes.data());
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    const auto name=midiAndroidState_.value("inputName",QStringLiteral("Android MIDI")).toString().toStdString();
    for (jsize i=0;i<n;++i) {
      const auto packed=static_cast<std::uint32_t>(bytes[i]);
      midi_.processIncomingMessage(static_cast<uint8_t>(packed&0xffu),
          static_cast<uint8_t>((packed>>8)&0x7fu),static_cast<uint8_t>((packed>>16)&0x7fu),name);
    }
  });
  inputPoll->start(4);

  auto* devicePoll=new QTimer(this);
  connect(devicePoll,&QTimer::timeout,this,[this] {
    const auto next=androidMidiState();
    if (next==midiAndroidState_) return;
    const bool lostInput=midiAndroidState_.value("inputConnected").toBool() &&
                         !next.value("inputConnected").toBool();
    const bool lostPackets=next.value("droppedPackets").toULongLong()!=midiAndroidState_.value("droppedPackets").toULongLong();
    midiAndroidState_=next;
    if (lostInput || lostPackets) releaseMidiJogs();
    emit midiUpdated();
  });
  devicePoll->start(250);

  // Java never holds a native pointer; queued opens are invalidated at shutdown.
  connect(this,&QObject::destroyed,[] {
    QJniObject::callStaticMethod<void>(kAndroidMidiBridge,"shutdown","()V");
  });
#endif
}

void StudioBackend::maybeAutoConnectKnownMidi() {
#ifdef Q_OS_WIN
  if (midiAutoSuppressed_ || midi_.hasOpenInput()) return;
  const auto devices=midi_.inputDevices();
  const int deviceId=MidiControllerManager::preferredKnownInput(devices);
  if(deviceId<0) { midiAutoAttempted_=false; return; }
  // A saved profile need not disable the recognized native device. Its
  // explicit mappings still win; opening the port never replaces them.
  if(midiAutoAttempted_) return;
  midiAutoAttempted_=true;
  connectMidiInput(deviceId);
#endif
}

bool StudioBackend::midiVciLocalAllowed() const {
  return !controlsLocked_ && !platformBackground_ && !concertMode_ && !stageView_ && !recoveryRestoring_ &&
      !linkClientRequested_ && link_.status().value("role")!=QLatin1String("client");
}

void StudioBackend::releaseMidiVciDeck(int deck) {
  if(deck<0 || deck>=4)return;
  if(midiVciScratchIdle_[deck])midiVciScratchIdle_[deck]->stop();
  if(midiVciBendTimer_[deck])midiVciBendTimer_[deck]->stop();
  midiVciBendHeld_[deck]={};
  const auto cue=midiVciCueTokens_[deck];
  midiVciCueTokens_[deck]=0;
  if(cue)transportCue(deck,false,cue);
  if(midiVciScratchActive_[deck]) {
    midiVciScratchActive_[deck]=false;
    submitControl({AudioControlOp::ControllerScratch,deck,0.,double(midiVciScratchEpoch_[deck]),0,0,false});
  }
  if(midiVciNudgeActive_[deck]) {
    midiVciNudgeActive_[deck]=false;
    submitControl({AudioControlOp::ControllerNudge,deck,0.,double(midiVciNudgeEpoch_[deck])});
  }
}

void StudioBackend::tickMidiVciBend(int deck) {
  if(deck<0 || deck>=4)return;
  const auto d=deckSnapshot(deck);
  const int sign=int(midiVciBendHeld_[deck][1])-int(midiVciBendHeld_[deck][0]);
  if(!midiVciLocalAllowed() || !d.frames() || !d.playing || d.scratching || d.reverse ||
      d.halfSpeedBusy() || d.cuePreviewOnly || d.transportCueDown || d.transportCueHeld ||
      d.backJumpPending || safeMode()) {releaseMidiVciDeck(deck);return;}
  if(!sign) {
    if(midiVciNudgeActive_[deck])
      submitControl({AudioControlOp::ControllerNudge,deck,0.,double(midiVciNudgeEpoch_[deck])});
    midiVciNudgeActive_[deck]=false;
    if(!midiVciBendHeld_[deck][0] && !midiVciBendHeld_[deck][1])midiVciBendTimer_[deck]->stop();
    return;
  }
  if(midiVciNudgeActive_[deck] && midiVciNudgeEpoch_[deck]!=d.transportCueEpoch) {releaseMidiVciDeck(deck);return;}
  midiVciNudgeEpoch_[deck]=d.transportCueEpoch;
  if(submitManualControl({AudioControlOp::ControllerNudge,deck,.06*sign,double(d.transportCueEpoch)}))
    midiVciNudgeActive_[deck]=true;
  else releaseMidiVciDeck(deck);
}

void StudioBackend::handleMidiControl(const MidiControlEvent& ev) {
  const QString target = QString::fromStdString(ev.target);
  const double v = std::clamp(static_cast<double>(ev.normalizedValue), 0.0, 1.0);
  const bool sx3=MidiControllerManager::isPioneerDdjSx3DeviceName(ev.deviceName);

  if (target == QLatin1String("mixer.crossfader")) {
    perform({{QStringLiteral("id"), 4}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 0}, {QStringLiteral("value"), v}});
    return;
  }
  if (target == QLatin1String("mixer.cueMix")) {
    perform({{"id",4},{"op","cueMix"},{"value",v}});
    return;
  }
  if (target == QLatin1String("mixer.master")) {
    perform({{QStringLiteral("id"), 4}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 1}, {QStringLiteral("value"), v}});
    return;
  }
  if (target == QLatin1String("talkover.toggle")) {
    if (ev.pressed) {
      const bool next = !(audioIo_.engineSnapshot().talkoverGain < 0.99f);
      setTalkover(next, -32.0, -10.0, 12.0, 220.0, true, false);
      if(!sx3) midi_.sendLedFeedback("talkover.toggle", next);
      emit concertUpdated();
    }
    return;
  }
  if (target == QLatin1String("mic.emergencyMute")) {
    if (ev.pressed) {
      setEmergencyMicMute(!emergencyMicMute());
      if(!sx3) midi_.sendLedFeedback("mic.emergencyMute", emergencyMicMute());
    }
    return;
  }
  if (target == QLatin1String("safeMode.toggle")) {
    if (ev.pressed) {
      setSafeMode(!safeMode());
      if(!sx3) midi_.sendLedFeedback("safeMode.toggle", safeMode());
    }
    return;
  }

  QString action;
  const int deck = parseDeckPrefix(target, action);
  if (deck < 0 || deck >= 4) return;
  const bool knownDeck=sx3 || (deck<2 && MidiControllerManager::isVestaxVci300DeviceName(ev.deviceName));

  if(action==QLatin1String("vciTransportCue")) {
    if(!knownDeck)return;
    if(!ev.pressed) {
      const auto token=midiVciCueTokens_[deck];midiVciCueTokens_[deck]=0;
      if(token)transportCue(deck,false,token);
    } else if(midiVciLocalAllowed() && !midiVciCueTokens_[deck]) {
      midiVciCueTokens_[deck]=transportCue(deck,true,0);
    }
    return;
  }
  if(action==QLatin1String("vciBendDown") || action==QLatin1String("vciBendUp")) {
    if(!knownDeck)return;
    if(!midiVciLocalAllowed()){releaseMidiVciDeck(deck);return;}
    const int which=action==QLatin1String("vciBendUp")?1:0;
    if(midiVciBendHeld_[deck][which]==ev.pressed)return;
    midiVciBendHeld_[deck][which]=ev.pressed;
    if(ev.pressed && !midiVciBendTimer_[deck]->isActive())midiVciBendTimer_[deck]->start();
    tickMidiVciBend(deck);
    return;
  }
  if(action==QLatin1String("vciKeyLock") || action==QLatin1String("vciPfl") ||
     action==QLatin1String("vciLoop") || action.startsWith(QLatin1String("vciLoopOut"))) {
    if(!knownDeck || !ev.pressed || !midiVciLocalAllowed())return;
    const auto d=deckSnapshot(deck);
    if(action==QLatin1String("vciKeyLock"))
      perform({{"id",deck},{"op","keyLock"},{"value",!d.keyLock}});
    else if(action==QLatin1String("vciPfl"))
      perform({{"id",deck},{"op","pfl"},{"value",!d.pfl}});
    else if(action==QLatin1String("vciLoop"))
      perform({{"id",deck},{"op","loop"},{"k",4}});
    else {
      bool ok=false;const int slot=action.mid(10).toInt(&ok)-1;
      if(!ok || slot<0 || slot>=3 || !d.frames() || d.scratching || d.cuePreviewOnly ||
         d.transportCueDown || d.transportCueHeld || d.reverse || d.halfSpeedBusy())return;
      auto loop=d;
      if(loop.loopEnabled)loop.loopEnabled=false;
      else {
        const double start=deckMeta_[deck].cues[std::size_t(slot)];
        if(start<0. || d.playhead<=start+64. || d.playhead>=double(d.frames()))return;
        loop.loopStart=start;loop.loopEnd=d.playhead;loop.loopEnabled=true;
      }
      if(submitManualControl({AudioControlOp::LoopSet,deck,loop.loopStart,loop.loopEnd,0,0,loop.loopEnabled})) {
        saveCues(deck,&loop);emit changed();
      }
    }
    return;
  }
  if(action==QLatin1String("vciTempo")) {
    if(knownDeck && midiVciLocalAllowed())
      perform({{"id",deck},{"op","tempo"},{"value",sx3 ? .92+v*.16 : .94+v*.12}});
    return;
  }
  if(action==QLatin1String("vciTouch") || action==QLatin1String("vciScratch") ||
     action==QLatin1String("vciNudge")) {
    if(!knownDeck)return;
    if(action==QLatin1String("vciTouch") && !ev.pressed) {
      releaseMidiVciDeck(deck);return;
    }
    // Local-only: do not send special local transport controls through
    // Link or fall through into the controller's own decks while paired.
    if(!midiVciLocalAllowed()) {releaseMidiVciDeck(deck);return;}
    const auto d=deckSnapshot(deck);
    if(action==QLatin1String("vciTouch")) {
      if(midiVciScratchActive_[deck] || !d.frames() || d.scratching ||
         d.transportCueDown || d.transportCueHeld || d.cuePreviewOnly)return;
      releaseMidiVciDeck(deck); // end any previous rim nudge
      midiVciScratchEpoch_[deck]=d.transportCueEpoch;
      if(submitManualControl({AudioControlOp::ControllerScratch,deck,0.,double(d.transportCueEpoch),0,0,true,true})) {
        midiVciScratchActive_[deck]=true;
      }
      return;
    }
    if(action==QLatin1String("vciScratch")) {
      if(!midiVciScratchActive_[deck])return;
      if(d.transportCueEpoch!=midiVciScratchEpoch_[deck]) {releaseMidiVciDeck(deck);return;}
      const double velocity=std::clamp(double(ev.platterVelocity),-4.,4.);
      if(submitManualControl({AudioControlOp::ControllerScratch,deck,velocity,double(midiVciScratchEpoch_[deck]),0,0,true}))
        midiVciScratchIdle_[deck]->start();
      else releaseMidiVciDeck(deck);
      return;
    }
    if(!d.playing && d.frames()>1 && !d.scratching && !midiVciScratchActive_[deck] &&
       !d.cuePreviewOnly && !d.transportCueDown && !d.transportCueHeld && !d.reverse) {
      const auto next=std::clamp(d.playhead+double(ev.relativeDelta)*54.,0.,double(d.frames()-1));
      submitManualControl({AudioControlOp::SeekFrame,deck,next});
      return;
    }
    if(midiVciScratchActive_[deck] || !d.frames() || !d.playing || d.scratching ||
       d.reverse || d.halfSpeedBusy() || d.cuePreviewOnly || d.transportCueDown ||
       d.transportCueHeld || d.backJumpPending)return;
    const double bend=std::clamp(double(ev.platterVelocity)*.08,-.08,.08);
    if(std::abs(bend)<1e-4)return;
    midiVciNudgeEpoch_[deck]=d.transportCueEpoch;
    if(submitManualControl({AudioControlOp::ControllerNudge,deck,bend,double(d.transportCueEpoch)}))
      midiVciNudgeActive_[deck]=true;
    return;
  }

  if (action == QLatin1String("play")) {
    if (ev.pressed) {
      const bool nowPlaying = !state(deck).value(QStringLiteral("playing")).toBool();
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("play")}, {QStringLiteral("value"), nowPlaying ? 1 : 0}});
      if(!sx3) midi_.sendLedFeedback(ev.target, state(deck).value(QStringLiteral("playing")).toBool());
    }
    return;
  }
  if (action == QLatin1String("cue")) {
    // Match the original Live UI's CUE behavior (hot-cue slot 1).
    if (ev.pressed) perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("pad")}, {QStringLiteral("k"), 0}});
    if(!sx3) midi_.sendLedFeedback(ev.target, ev.pressed);
    return;
  }
  if (action == QLatin1String("sync")) {
    if (ev.pressed) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("match")}, {QStringLiteral("value"), 1}});
      if(!sx3) midi_.sendLedFeedback(ev.target, state(deck).value(QStringLiteral("syncState")).toInt()>=2);
    }
    return;
  }
  if (action == QLatin1String("jog")) {
    const double vel = std::clamp(static_cast<double>(ev.relativeDelta) * 0.25, -4.0, 4.0);
    if (std::abs(vel) > 1e-4) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("wheel")},
               {QStringLiteral("drag"), true}, {QStringLiteral("bend"), vel}});
      // An immediate release in the same call used to cancel the jog before
      // the audio thread observed it. Hold for a bounded interval between ticks.
      const auto generation=++midiJogGeneration_[deck];
      midiJogActive_[deck]=true;
      QTimer::singleShot(45,this,[this,deck,generation] {
        if (midiJogGeneration_[deck]!=generation) return;
        midiJogActive_[deck]=false;
        perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("wheel")},
                 {QStringLiteral("drag"), false}, {QStringLiteral("bend"), 0.0}});
      });
    }
    return;
  }
  if (action == QLatin1String("trim")) {
    perform({{"id",deck},{"op","trim"},{"value",v*2.0}});
    return;
  }
  if (action == QLatin1String("volume")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4}, {QStringLiteral("value"), v}});
    return;
  }
  if (action == QLatin1String("eqLow")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 1}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("eqMid")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 2}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("eqHigh")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("level")}, {QStringLiteral("k"), 2 + deck * 4 + 3}, {QStringLiteral("value"), v * 2.0}});
    return;
  }
  if (action == QLatin1String("filter")) {
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("filter")}, {QStringLiteral("value"), (v * 2.0) - 1.0}});
    return;
  }
  if (action == QLatin1String("tempo")) {
    // Map 0..1 fader to -8%..+8% pitch/tempo range (0.92..1.08)
    perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("tempo")}, {QStringLiteral("value"), 0.92 + v * 0.16}});
    return;
  }
  if (action.startsWith(QLatin1String("pad")) && ev.pressed) {
    bool ok = false;
    const int padNum = action.mid(3).toInt(&ok);
    if (ok && padNum >= 1 && padNum <= 8) {
      perform({{QStringLiteral("id"), deck}, {QStringLiteral("op"), QStringLiteral("pad")}, {QStringLiteral("k"), padNum - 1}});
      if(!sx3) midi_.sendLedFeedback(ev.target, true);
    }
  }
}

QVariantMap StudioBackend::midiStatus() const {
  QVariantMap status;
#ifdef Q_OS_ANDROID
  status=midiAndroidState_;
  status["backend"]=midiAndroidState_.value("available").toBool()
      ? QStringLiteral("Android MidiManager (USB MIDI 1.0)") : QStringLiteral("Android MIDI unavailable");
#else
  QVariantList ins, outs;
  for (const auto& d : midi_.inputDevices()) {
    ins.append(QVariantMap{
      {QStringLiteral("id"), d.id},
      {QStringLiteral("name"), QString::fromStdString(d.name)},
      {QStringLiteral("connected"), d.connected}
    });
  }
  for (const auto& d : midi_.outputDevices()) {
    // The Windows software synthesizer is not a controller LED port.
    if (QString::fromStdString(d.name).contains("Microsoft GS Wavetable Synth",Qt::CaseInsensitive)) continue;
    outs.append(QVariantMap{
      {QStringLiteral("id"), d.id},
      {QStringLiteral("name"), QString::fromStdString(d.name)},
      {QStringLiteral("connected"), d.connected}
    });
  }
  status["backend"]=QString::fromStdString(midi_.backendName());
  status["inputs"]=ins;
  status["outputs"]=outs;
  status["inputConnected"]=midi_.hasOpenInput();
  status["outputConnected"]=midi_.hasOpenOutput();
  for(const auto& d:midi_.inputDevices()) if(d.connected) status["inputName"]=QString::fromStdString(d.name);
  for(const auto& d:midi_.outputDevices()) if(d.connected) status["outputName"]=QString::fromStdString(d.name);
  status["receivedPackets"]=qulonglong(midi_.receivedInputPackets());
  status["droppedPackets"]=qulonglong(midi_.droppedInputPackets());
  status["inputError"]=QString::fromStdString(midi_.inputError());
#endif
  status["sx3Native"]=status.value("inputConnected").toBool() &&
    MidiControllerManager::isPioneerDdjSx3DeviceName(status.value("inputName").toString().toStdString());
  const auto prof=midi_.activeProfile();
  status["learning"]=midi_.isLearning();
  status["learnTarget"]=QString::fromStdString(midi_.learnTarget());
  status["mappingCount"]=static_cast<int>(prof.mappings.size());
  status["profileName"]=QString::fromStdString(prof.name);
  return status;
}

void StudioBackend::refreshMidiDevices() {
#ifdef Q_OS_ANDROID
  const auto next=androidMidiState();
  if (midiAndroidState_.value("inputConnected").toBool() && !next.value("inputConnected").toBool())
    releaseMidiJogs();
  midiAndroidState_=next;
#else
  const bool hadInput=midi_.hasOpenInput();
  midi_.refreshDevices();
  if(hadInput&&!midi_.hasOpenInput()) {releaseMidiJogs();midiAutoAttempted_=false;}
  maybeAutoConnectKnownMidi();
#endif
  emit midiUpdated();
}

bool StudioBackend::connectMidiInput(int deviceId) {
#ifdef Q_OS_ANDROID
  releaseMidiJogs();
  const bool ok=QJniObject::callStaticMethod<jboolean>(kAndroidMidiBridge,"openInput","(I)Z",static_cast<jint>(deviceId));
  refreshMidiDevices();
  if (!ok) emit problem(midiAndroidState_.value("inputError",QStringLiteral("MIDI input unavailable.")).toString());
#else
  midiAutoSuppressed_=false;
  releaseMidiJogs();
  const bool ok = midi_.openInputDevice(deviceId);
  if(ok) {
    for(const auto& d:midi_.inputDevices()) if(d.connected) {
      midi_.installVestaxVci300BasicIfEmpty(d.name);
      break;
    }
  } else if(!midi_.inputError().empty()) emit problem(QString::fromStdString(midi_.inputError()));
  emit midiUpdated();
#endif
  // Android true means the request was accepted; status changes to connected
  // only after Java confirms the device and port opened successfully.
  return ok;
}

bool StudioBackend::connectMidiOutput(int deviceId) {
#ifdef Q_OS_ANDROID
  const bool ok=QJniObject::callStaticMethod<jboolean>(kAndroidMidiBridge,"openOutput","(I)Z",static_cast<jint>(deviceId));
  refreshMidiDevices();
  if (!ok) emit problem(midiAndroidState_.value("outputError",QStringLiteral("MIDI output unavailable.")).toString());
#else
  for(const auto& d:midi_.outputDevices()) if(d.id==deviceId &&
      QString::fromStdString(d.name).contains("Microsoft GS Wavetable Synth",Qt::CaseInsensitive)) {
    emit problem(QStringLiteral("Select a controller MIDI LED port, not the Windows synthesizer."));
    return false;
  }
  const bool ok = midi_.openOutputDevice(deviceId);
  emit midiUpdated();
#endif
  return ok;
}

void StudioBackend::releaseMidiJogs() {
  midi_.resetVestaxJogInput();
  for(int d=0;d<4;++d)releaseMidiVciDeck(d);
  for (int d=0;d<4;++d) {
    ++midiJogGeneration_[d];
    if (!midiJogActive_[d]) continue;
    midiJogActive_[d]=false;
    // Do not release another device's or a mouse/touch gesture.
    if (link_.status().value("role") == QLatin1String("client")) {
      perform({{"id",d},{"op","wheel"},{"drag",false},{"bend",0.0}});
    } else {
      submitControl({AudioControlOp::Scratch,d,0,0,0,0,false});
    }
  }
}

void StudioBackend::disconnectMidi() {
#ifdef Q_OS_ANDROID
  QJniObject::callStaticMethod<void>(kAndroidMidiBridge,"closePorts","()V");
  midiAndroidState_=androidMidiState();
#else
  midiAutoSuppressed_=true;
  midi_.closeAllDevices();
#endif
  releaseMidiJogs();
  emit midiUpdated();
}

void StudioBackend::startMidiLearn(const QString& target, const QString& type) {
  releaseMidiJogs();
  midi_.startLearn(target.toStdString(), MidiControllerManager::parseControlType(type.toStdString()));
  emit midiUpdated();
}

void StudioBackend::cancelMidiLearn() {
  midi_.cancelLearn();
  emit midiUpdated();
}

QVariantList StudioBackend::midiMappings() const {
  QVariantList out;
  for (const auto& m : midi_.mappings()) {
    out.append(QVariantMap{
      {QStringLiteral("midiKey"), QString::fromStdString(m.midiKey)},
      {QStringLiteral("target"), QString::fromStdString(m.target)},
      {QStringLiteral("type"), QString::fromLatin1(MidiControllerManager::controlTypeName(m.type))},
      {QStringLiteral("invert"), m.invert},
      {QStringLiteral("sensitivity"), static_cast<double>(m.sensitivity)}
    });
  }
  return out;
}

bool StudioBackend::removeMidiMapping(const QString& midiKey) {
  releaseMidiJogs();
  const bool removed = midi_.removeMapping(midiKey.toStdString());
  if (removed) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    emit midiUpdated();
  }
  return removed;
}

void StudioBackend::clearMidiMappings() {
  releaseMidiJogs();
  midi_.clearMappings();
  midi_.setProfileMetadata("Default Controller","","");
  midi_.saveProfileToFile(midiProfilePath().toStdString());
  emit midiUpdated();
}

QString StudioBackend::exportMidiProfile() const {
  return QString::fromStdString(midi_.exportProfileJson());
}

int StudioBackend::importMidiProfile(const QString& json) {
  releaseMidiJogs();
  const int count = midi_.importProfileJson(json.toStdString());
  if (count > 0) {
    midi_.saveProfileToFile(midiProfilePath().toStdString());
    emit midiUpdated();
  }
  return count;
}

bool StudioBackend::saveMidiProfileFile(const QUrl& url) const {
  return writeMidiDocument(midiDocumentPath(url),url.isLocalFile(),
                            QByteArray::fromStdString(midi_.exportProfileJson()));
}

int StudioBackend::loadMidiProfileFile(const QUrl& url) {
  const auto bytes=readMidiDocument(midiDocumentPath(url));
  if (!validMidiProfile(bytes)) return 0;
  releaseMidiJogs();
  const int count=midi_.importProfileJson(bytes.toStdString());
  if (count>0) {
    // Preserve legacy merge semantics (not a replace-all). The active profile
    // has been loaded even if its private persistence fails; report that
    // separately and do not silently promise durability.
    if (!writeMidiDocument(midiProfilePath(),true,QByteArray::fromStdString(midi_.exportProfileJson())))
      emit problem(QStringLiteral("MIDI mappings loaded for this session; could not save the private profile."));
    emit midiUpdated();
  }
  return count;
}

bool StudioBackend::sendMidiLed(const QString& target, bool active) {
  return midi_.sendLedFeedback(target.toStdString(), active);
}

QVariantList StudioBackend::midiMonitorLog() const {
  QVariantList out;
  for (const auto& m : midi_.recentMessages(120)) {
    out.append(QVariantMap{
      {QStringLiteral("status"), static_cast<int>(m.status)},
      {QStringLiteral("data1"), static_cast<int>(m.data1)},
      {QStringLiteral("data2"), static_cast<int>(m.data2)},
      {QStringLiteral("hex"), QString("%1 %2 %3").arg(int(m.status),2,16,QLatin1Char('0')).arg(int(m.data1),2,16,QLatin1Char('0')).arg(int(m.data2),2,16,QLatin1Char('0')).toUpper()},
      {QStringLiteral("timestampMs"), qulonglong(m.timestampMs)},
      {QStringLiteral("key"), QString::fromStdString(MidiControllerManager::makeMidiKey(m.status, m.data1))},
      {QStringLiteral("device"), QString::fromStdString(m.deviceName)},
      {QStringLiteral("outgoing"), m.outgoing}
    });
  }
  return out;
}

void StudioBackend::clearMidiMonitor() {
  midi_.clearMonitorLog();
  emit midiUpdated();
}

void StudioBackend::injectMidiMessage(int status, int data1, int data2, const QString& deviceName) {
  midi_.processIncomingMessage(
      static_cast<uint8_t>(status & 0xFF),
      static_cast<uint8_t>(data1 & 0x7F),
      static_cast<uint8_t>(data2 & 0x7F),
      deviceName.toStdString());
}

} // namespace djfila
