#include <memory> // Heavy native engine fixtures must not exhaust the Windows thread stack.
#include "audio_device_policy.hpp"
#include <bit>
#include <cstring>
#include <atomic>
#include <cmath>
#include <thread>
#include "recording_export.hpp"
#include "android_saf.hpp"
#include "mic_input_adapter.hpp"
#include "update_verifier.hpp"
#include "djfila/phantom_link_crypto.hpp"
#include <QtEndian>
#include "track_profile.hpp"
#include <QQuickWindow>
#include <QImage>
#include <QFontDatabase>
#include <QRawFont>
#include <QTouchEvent>
#include <QQuickItem>
#include <QProcess>
#include <QTemporaryDir>
#include <QSemaphore>
#include <QTimer>
#include "threaded_audio_sink.hpp"
#include "overview.hpp"
#include "wave_band_bin.hpp"
#include "media.hpp"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QDataStream>
#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <QSettings>
#include <QFileInfo>
#include <QUuid>
#include <QStandardPaths>
#include "studio_backend.hpp"

#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlProperty>
#include <QQuickStyle>
#include <QtTest/QtTest>

// StudioBackend uses explicit organization/application QSettings, so the
// unique QCoreApplication name isolates the catalog but not discovery roots.
// Save the prior key and restore it even when a QCOMPARE/QVERIFY returns early.
struct ScanRootSettingsIsolation {
  QSettings settings{QStringLiteral("DjFila"), QStringLiteral("Studio")};
  const QString key=QStringLiteral("library/discoveryRoots");
  const bool hadValue=settings.contains(key);
  const QVariant prior=settings.value(key);
  ScanRootSettingsIsolation() { settings.remove(key); settings.sync(); }
  ~ScanRootSettingsIsolation() {
    if (hadValue) settings.setValue(key,prior); else settings.remove(key);
    settings.sync();
  }
};

class DjFilaQtIntegrationTests : public QObject {
  Q_OBJECT
  const QString runId_=QUuid::createUuid().toString(QUuid::WithoutBraces);
private slots:
  void initTestCase() {
    QQuickStyle::setStyle(QStringLiteral("Basic"));
#ifdef Q_OS_WIN
    if (!qEnvironmentVariableIsEmpty("PHANTOM_DESKTOP_PREVIEW_DIR")) {
      // Offscreen screenshot verification must not silently accept tofu text.
      const auto fontRoot=QDir(qEnvironmentVariable("WINDIR",QStringLiteral("C:/Windows"))).filePath("Fonts");
      for (const auto name: {"segoeui.ttf","segoeuib.ttf","consola.ttf"}) {
        const int id=QFontDatabase::addApplicationFont(QDir(fontRoot).filePath(QString::fromLatin1(name)));
        QVERIFY2(id>=0,"Windows test font unavailable");
      }
      QGuiApplication::setFont(QFont(QStringLiteral("Segoe UI"),9));
      const auto raw=QRawFont::fromFont(QGuiApplication::font());
      QVERIFY2(raw.isValid() && raw.supportsCharacter(QChar('P')) &&
          raw.supportsCharacter(QChar('1')),"Desktop review font cannot render Latin text");
    }
#endif
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName("DjFilaTest-"+runId_);
  }
  void init() {
    QCoreApplication::setApplicationName(QString("DjFilaTest-%1-%2").arg(runId_,QString::fromLatin1(QTest::currentTestFunction())));
  }
  void testPlatformImportAndMicrophoneAdapter() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path=dir.filePath("example.wav");
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write("test"),4);
    f.close();
    QString display,error;
    QCOMPARE(djfila::resolveMediaSourcePath(QUrl::fromLocalFile(path).toString(), display,error),
             QFileInfo(path).canonicalFilePath());
    QCOMPARE(display,QStringLiteral("example.wav"));
    QVERIFY(error.isEmpty());
    QVERIFY(djfila::resolveMediaSourcePath(dir.filePath("missing.wav"),display,error).isEmpty());
    QVERIFY(!error.isEmpty());
    QVERIFY(!djfila::PlatformAudioSession::isAndroidPlatform());
    QCOMPARE(djfila::PlatformAudioSession::windowInsets().value("top").toInt(),0);
    QCOMPARE(djfila::PlatformAudioSession::takeInterruptionEvents(),0);
    QVERIFY(djfila::resolveMediaSourcePath("content://no-document",display,error).isEmpty());

    QAudioFormat fmt;
    fmt.setSampleRate(24000);
    fmt.setChannelCount(2);
    fmt.setSampleFormat(QAudioFormat::Int16);
    const qint16 input[]={0,32767,16384,-32768,0,32767};
    const QByteArray data(reinterpret_cast<const char*>(input), sizeof(input));
    djfila::MicInputAdapter complete(fmt), fragmented(fmt);
    const auto expected=complete.consume(data);
    QCOMPARE(expected.size(),size_t(5));
    QVERIFY(std::abs(expected[0])<1e-5f);
    QVERIFY(std::abs(expected[1]-0.25f)<0.001f);
    QVERIFY(std::abs(expected[2]-0.5f)<0.001f);
    QVERIFY(std::abs(expected[3]-0.25f)<0.001f);
    QVERIFY(std::abs(expected[4])<1e-5f);
    auto partial=fragmented.consume(data.left(3));
    QVERIFY(partial.empty());
    const auto tail=fragmented.consume(data.mid(3));
    QVERIFY(tail==expected);
  }

  void testMobileMediaOutputPolicy() {
    using djfila::AudioOutputCandidate;
    using djfila::defaultMediaOutputIndex;
    std::vector<AudioOutputCandidate> devices{
      {"1","Built in earpiece (Pixel 9)"},{"2","Built in speaker (Pixel 9)"},
      {"3","Wired headphones"},{"4","USB audio"}};
    // Never automatically use Qt's earpiece fallback for media.
    QCOMPARE(defaultMediaOutputIndex({devices[0],devices[1]},"1","",true),1);
    // Android 13+'s actual media routing takes precedence, including external devices.
    QCOMPARE(defaultMediaOutputIndex(devices,"1","3",true),2);
    QCOMPARE(defaultMediaOutputIndex(devices,"1","2",true),1);
    QCOMPARE(defaultMediaOutputIndex(devices,"2","4",true),3);
    // Older Android keeps the Qt default headset, even if speaker is present.
    QCOMPARE(defaultMediaOutputIndex(devices,"3","",true),2);
    // Unknown OS route must not silently spill into built-in speakers.
    QCOMPARE(defaultMediaOutputIndex({devices[0],devices[1]},"2","9",true),-1);
    QCOMPARE(defaultMediaOutputIndex({devices[0]},"1","",true),-1);
    // Desktop default selection remains unchanged.
    QCOMPARE(defaultMediaOutputIndex(devices,"1","3",false),0);
  }

  void testPlaylistMixAndTakeover() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto first=folder.filePath("a.wav"),second=folder.filePath("b.wav");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
        "sine=frequency=221:duration=4:sample_rate=48000",first}),0);
    QVERIFY(QFile::copy(first,second));
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    QSignalSpy loaded(&studio,&djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0,first));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,12000);
    studio.action(0,1);
    QVariantList queue{QVariantMap{{"path",first}},QVariantMap{{"path",second}}};
    QVERIFY(studio.startPlaylistMix(queue));
    // Monitoring and global master gain do not seize playlist automation.
    studio.perform({{"op","pfl"},{"id",0},{"value",1.}});
    studio.perform({{"op","level"},{"id",4},{"k",1},{"value",0.7}});
    QVERIFY(studio.automix());
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,12000);
    auto& engine=studio.audioEngine();
    engine.deck(0).playhead=150000;
    QTRY_VERIFY_WITH_TIMEOUT(engine.deck(1).playing,2000);
    engine.deck(0).playhead+=10000;
    engine.deck(1).playhead+=10000;
    QTRY_VERIFY_WITH_TIMEOUT(studio.value(0)>0.1 && studio.value(0)<0.9,2000);
    studio.perform({{"op","level"},{"id",4},{"k",0},{"value",0.32}});
    QVERIFY(!studio.automix());
    engine.deck(0).playhead+=12000;
    engine.deck(1).playhead+=12000;
    QTest::qWait(140);
    QCOMPARE(studio.value(0),0.32);
    QVERIFY(engine.deck(0).playing);
    QVERIFY(engine.deck(1).playing);
  }

  void testOneTapAutomate() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    auto& engine=studio.audioEngine();
    std::vector<float> signal(48000*10,0.25f);
    engine.loadDeckBuffer(0,signal,signal);
    studio.action(0,1);
    QVERIFY(!studio.startDeckTransition());
    QVERIFY(engine.deck(0).playing);
    engine.loadDeckBuffer(1,signal,signal);
    studio.perform({{"op","level"},{"id",4},{"k",0},{"value",0.}});
    studio.perform({{"op","automix"},{"id",4},{"value",1.}});
    QVERIFY(studio.automix());
    float l[256]{},r[256]{};
    djfila::EngineOutputs out{};out.masterL=l;out.masterR=r;
    auto render=[&](){for(int k=0;k<760;++k)engine.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);};
    render();
    QTRY_VERIFY_WITH_TIMEOUT(!studio.automix(),1000);
    QVERIFY(!engine.deck(0).playing && engine.deck(1).playing);
    QCOMPARE(studio.value(0),1.);
    studio.perform({{"op","automix"},{"id",4},{"value",1.}});
    QVERIFY(studio.automix());
    render();
    QTRY_VERIFY_WITH_TIMEOUT(!studio.automix(),1000);
    QVERIFY(engine.deck(0).playing && !engine.deck(1).playing);
    // Both decks playing: dominant side determines outgoing. Manual crossfader
    // interrupts without loading anything or pausing either deck.
    studio.action(1,1);studio.perform({{"op","level"},{"id",4},{"k",0},{"value",0.25}});
    studio.perform({{"op","automix"},{"id",4},{"value",1.}});
    QVERIFY(studio.automix());
    studio.perform({{"op","level"},{"id",4},{"k",0},{"value",0.4}});
    QVERIFY(!studio.automix());
    QVERIFY(engine.deck(0).playing && engine.deck(1).playing);
    QCOMPARE(studio.value(0),0.4);
  }

  void testGhostMixOptInAndManualTakeover() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    auto& e=studio.audioEngine();
    QVERIFY(!studio.ghostMixEnabled());
    std::vector<float> tone(48000*34,.12f); // deterministic synthetic signal
    for (int d=0;d<2;++d) {
      e.loadDeckBuffer(d,tone,tone,120.);
      studio.deckMeta_[d].path=QStringLiteral("ghost-fixture-%1").arg(d);
      auto& a=studio.deckMeta_[d].smart;
      a.bpm=120.;a.bpmConfidence=1.;a.manualOverride=true;a.isVariableTempo=false;
    }
    studio.perform({{"id",4},{"op","level"},{"k",0},{"value",0.}});
    studio.perform({{"id",0},{"op","play"},{"value",1.}});
    e.deck(1).playhead=48000.;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine,&QQmlApplicationEngine::warnings,this,[&](const QList<QQmlError>& w){warnings.append(w);});
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath("AppRoot.qml")));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
    window->setProperty("splashVisible",false);window->resize(1280,800);window->show();
    window->setProperty("activeWorkspace",4);
    auto find=[](auto&& self,QQuickItem* root,const QString& name)->QQuickItem* {
      if(!root)return nullptr;if(root->objectName()==name)return root;
      for(auto* child:root->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto* arm=find(find,window->contentItem(),QStringLiteral("phantomGhostMixToggle"));QVERIFY(arm);
    QTRY_VERIFY_WITH_TIMEOUT(arm->isVisible() && arm->isEnabled(),1500);
    QTest::qWait(120);
    const auto point=arm->mapToScene(arm->boundingRect().center()).toPoint();
    QVERIFY(QRect(QPoint(),window->size()).contains(point));
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point);
    QTRY_VERIFY_WITH_TIMEOUT(studio.ghostMixEnabled(),1000);
    // 11 bars left: no prep before the actual inactivity interval; a
    // compatible preloaded standby is preserved at its exact cue.
    e.deck(0).playhead=48000.*12.;
    QTest::qWait(150);
    QCOMPARE(studio.ghostFrom_,-1);QVERIFY(!studio.automix() && !e.deck(1).playing);
    QTRY_COMPARE_WITH_TIMEOUT(studio.ghostFrom_,0,10000);
    QVERIFY(!studio.ghostChoosing_ && studio.ghostLoadDeck_<0);
    QCOMPARE(e.deck(1).playhead,48000.);
    QVERIFY(!studio.automix() && !e.deck(1).playing);
    window->setProperty("activeWorkspace",0);
    auto* quick=find(find,window->contentItem(),QStringLiteral("phantomQuickAutomateButton"));QVERIFY(quick);
    QTRY_COMPARE_WITH_TIMEOUT(quick->property("text").toString(),QStringLiteral("Ghost off"),1500);
    // Enter the eight-bar transition window, keeping the manually set cue
    // and unlike Key Lock states: never seek or claim mixed phase alignment.
    e.deck(1).keyLock=true;e.deck(0).playhead=48000.*19.;
    QTRY_VERIFY_WITH_TIMEOUT(studio.automix() && e.deck(1).playing,1500);
    QCOMPARE(e.deck(1).playhead,48000.);
    QCOMPARE(e.deck(1).rate,1.f);
    QVERIFY(e.deck(1).keyLock && !e.deck(0).keyLock);
    QCOMPARE(e.deck(0).playhead,48000.*19.);
    studio.perform({{"id",4},{"op","level"},{"k",0},{"value",.35}});
    QVERIFY(!studio.ghostMixEnabled() && !studio.automix());
    QVERIFY(e.deckTransitionStatus()==djfila::AudioEngine::DeckTransitionStatus::Cancelled);
    QVERIFY(e.deck(0).playing && e.deck(1).playing);
    QCOMPARE(studio.value(0),.35);

    // A new explicit arm is allowed; a completed automatic transition
    // retires only its own outgoing deck and leaves the session armed.
    studio.perform({{"id",1},{"op","play"},{"value",0.}});
    studio.perform({{"id",4},{"op","level"},{"k",0},{"value",0.}});
    e.deck(1).keyLock=false;e.deck(1).playhead=48000.;
    QTRY_VERIFY_WITH_TIMEOUT(!studio.transitionSettlePending_,1000);
    QVERIFY(studio.setGhostMix(true));
    QTRY_VERIFY_WITH_TIMEOUT(studio.automix(),10000);
    float l[256]{},r[256]{};
    djfila::EngineOutputs out{};out.masterL=l;out.masterR=r;
    for(int k=0;k<3000 && e.deckTransitionStatus()==djfila::AudioEngine::DeckTransitionStatus::Running;++k)
      e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.automix(),1500);
    QVERIFY(!e.deck(0).playing && e.deck(1).playing && studio.ghostMixEnabled());
    QCOMPARE(studio.ghostRetiredPath_[0],studio.deckMeta_[0].path);
    QVERIFY(studio.ghostPlayed_.contains(studio.deckMeta_[0].path));
    QVERIFY(studio.ghostPlayed_.contains(studio.deckMeta_[1].path));
    QCOMPARE(studio.value(0),1.);
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,
        quick->mapToScene(quick->boundingRect().center()).toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(!studio.ghostMixEnabled(),1000);
    QVERIFY(e.deck(1).playing);
    studio.setSafeMode(true);QVERIFY(!studio.setGhostMix(true));studio.setSafeMode(false);
    studio.setControlsLocked(true);QVERIFY(!studio.setGhostMix(true));studio.setControlsLocked(false);
    QVERIFY(studio.setGhostMix(true));studio.setConcertMode(true);
    QVERIFY(!studio.ghostMixEnabled() && e.deck(1).playing);
    studio.setConcertMode(false);
    // No persisted opt-in, even if another backend is constructed while
    // this session is armed (the second session must still start off).
    QVERIFY(studio.setGhostMix(true));
    auto fresh=std::make_unique<djfila::StudioBackend>();
    QVERIFY(!fresh->ghostMixEnabled() && !fresh->automix());
    QVERIFY2(warnings.isEmpty(),"Ghost Mix controls must not introduce QML warnings");
  }

  void testGhostMixAnalyzedLibraryAndSupersession() {
    QTemporaryDir folder;QVERIFY(folder.isValid());
    const auto missing=folder.filePath("a_missing.wav");
    const auto candidate=folder.filePath("z_candidate.wav");
    const auto outgoing=folder.filePath("q_outgoing.wav");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=221:duration=40:sample_rate=48000",missing}),0);
    QVERIFY(QFile::copy(missing,candidate));QVERIFY(QFile::copy(missing,outgoing));
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    auto& e=studio.audioEngine();
    QSignalSpy loaded(&studio,&djfila::StudioBackend::loaded);
    for (const auto& path:{missing,candidate,outgoing}) {
      const int before=loaded.count();
      QVERIFY(studio.openTrack(0,path));
      QTRY_VERIFY_WITH_TIMEOUT(loaded.count()>before,12000);
      QVERIFY(studio.correctGrid(0,120.,0.));
    }
    // Freshness selection must reject a cached but now missing file.
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(missing) || QFile::remove(missing),5000);
    studio.perform({{"id",4},{"op","level"},{"k",0},{"value",0.}});
    studio.perform({{"id",0},{"op","play"},{"value",1.}});
    const auto activePath=studio.deckMeta_[0].path;
    QVERIFY(studio.setGhostMix(true));
    QTest::qWait(8150); // more than twelve bars: no preparation yet
    QCOMPARE(studio.ghostFrom_,-1);
    e.deck(0).playhead=48000.*19.;
    studio.tickGhostMix();
    QVERIFY(studio.ghostChoosing_);
    // Race the queued analysis result with a real manual crossfader move.
    studio.perform({{"id",4},{"op","level"},{"k",0},{"value",.1}});
    QVERIFY(!studio.ghostMixEnabled());
    QTest::qWait(350);
    QCOMPARE(e.deck(1).frames(),std::size_t(0));QVERIFY(e.deck(0).playing);
    QCOMPARE(studio.deckMeta_[0].path,activePath);
    // Re-arm and let the verified candidate load without starting playback.
    QVERIFY(studio.setGhostMix(true));
    QTRY_VERIFY_WITH_TIMEOUT(e.deck(1).frames()>0,20000);
    QCOMPARE(studio.deckMeta_[1].path,QFileInfo(candidate).canonicalFilePath());
    QVERIFY(studio.ghostMixEnabled() && !studio.automix() && !e.deck(1).playing);
    QCOMPARE(studio.deckMeta_[0].path,activePath);
    studio.perform({{"id",1},{"op","tempo"},{"value",1.01}});
    QVERIFY(!studio.ghostMixEnabled() && e.deck(0).playing && !e.deck(1).playing);

    // Empty standby with only previously played/missing entries must not
    // repeat a song or choose an arbitrary unknown track. Seed the played set
    // as a completed earlier Ghost transition would (tested above).
    const auto played=studio.deckMeta_[1].path;
    ++studio.generation_[1];studio.deckMeta_[1].path.clear();e.loadDeckBuffer(1,{},{});
    QVERIFY(studio.setGhostMix(true));
    studio.ghostPlayed_.insert(played);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.ghostMixEnabled(),16000);
    QVERIFY(studio.ghostMixStatus().contains(QStringLiteral("no compatible")));
    QVERIFY(e.deck(0).playing && !e.deck(1).playing);
    // Unknown outgoing BPM is never interpreted as the render fallback 120.
    studio.deckMeta_[0].smart.bpm=0.;studio.deckMeta_[0].smart.bpmConfidence=0.;
    studio.deckMeta_[0].smart.manualOverride=false;
    QVERIFY(studio.setGhostMix(true));studio.tickGhostMix();
    QVERIFY(studio.ghostMixStatus().contains(QStringLiteral("reliable BPM")));
    QVERIFY(!studio.automix() && !e.deck(1).playing);
    // End-of-track while still waiting cannot trigger a late unsolicited Play.
    studio.perform({{"id",0},{"op","play"},{"value",0.}});
    studio.tickGhostMix();
    QVERIFY(!e.deck(0).playing && !e.deck(1).playing && !studio.automix());
    studio.setGhostMix(false);
  }

  void testAutomateManualControlPolicy() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    auto& e=studio.audioEngine();
    using Status=djfila::AudioEngine::DeckTransitionStatus;
    std::vector<float> signal(48000*10,.25f);
    for(int i=0;i<4;++i)e.loadDeckBuffer(i,signal,signal);
    auto perform=[&](const char* op,int id,double value=0.,int k=0) {
      studio.perform({{"op",QString::fromUtf8(op)},{"id",id},{"value",value},{"k",k}});
    };
    auto begin=[&]() {
      e.deck(0).playing=true;
      for(int i=1;i<4;++i){e.deck(i).playing=false;e.deck(i).scratching=false;}
      perform("level",4,0.,0);
      perform("automix",4,1.);
      QVERIFY(studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Running);
    };
    begin();
    perform("pfl",0,1.);QVERIFY(e.deck(0).pfl);
    perform("pfl",1,1.);QVERIFY(e.deck(1).pfl);
    perform("level",4,.7,1);QCOMPARE(e.masterGainTarget(),.7f);
    perform("cueMix",0,.8);QCOMPARE(e.cueBlend(),.8f);
    perform("splitCue",1,1.);QVERIFY(e.splitCueEnabled());
    perform("level",4,.5,10); // C volume
    perform("level",4,.5,15); // D EQ
    perform("filter",2,.3);perform("tempo",3,1.1);
    perform("pad",0,0.,3); // store a new cue, not seek
    perform("clearCue",0,0.,3);
    studio.perform({{"op","wheel"},{"id",0},{"drag",false},{"bend",0.0}});
    QVERIFY(studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Running);
    perform("level",4,.34,0);
    QVERIFY(!studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Cancelled);
    QCOMPARE(studio.value(0),.34);
    QCOMPARE(e.crossfaderPosition(),.34f);

    begin();perform("play",0,0.);
    QVERIFY(!studio.automix());QVERIFY(!e.deck(0).playing);
    begin();perform("automix",4,0.);
    QVERIFY(!studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Cancelled);
    begin();perform("play",2,1.);
    QVERIFY(!studio.automix());QVERIFY(e.deck(2).playing);
    begin();studio.action(3,1);
    QVERIFY(!studio.automix());QVERIFY(e.deck(3).playing);
    begin();studio.perform({{"op","wheel"},{"id",3},{"drag",true},{"bend",.5}});
    QVERIFY(!studio.automix());QVERIFY(e.deck(3).scratching);
    begin();perform("filter",1,.3);
    QVERIFY(!studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Cancelled);
    begin();studio.setCurve(2);
    QVERIFY(!studio.automix());QVERIFY(e.deckTransitionStatus()==Status::Cancelled);
  }

  void testRecordingLifecycleThroughStudio() {
    QTemporaryDir dir;QVERIFY(dir.isValid());
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    QVERIFY(studio.loadDemoTracks());studio.perform({{"id",0},{"op","play"},{"value",1}});
    auto& io=studio.audioIo();io.startStream(256,2,48000,djfila::DevicePcm::Int16,2048);io.setRealtimeActive(true);
    QByteArray packet(2048*4,0);
    for(int n=0;n<3;++n) {
      QDir parent(dir.path());const QString folder=parent.filePath(QString::number(n));
      QVERIFY(studio.startMultitrackRecording(folder,false));
      QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
      studio.stopMultitrackRecording();
      QVERIFY(!studio.recorderStatus().value("active").toBool());
      QCOMPARE(studio.recorderStatus().value("framesWritten").toLongLong(),2048LL);
      const auto files=QDir(folder).entryInfoList({"*.wav"},QDir::Files);
      QCOMPARE(files.size(),3);
      for(const auto& file:files)QCOMPARE(file.size(),qint64(44+2048*4));
      QVERIFY(studio.state(0).value("playing").toBool());
    }
    io.setRealtimeActive(false);io.stopStream();
  }

  void testExportCopies() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (auto fmt:{djfila::WavFormat::Pcm16,djfila::WavFormat::Float32}) {
      auto path=dir.filePath(fmt==djfila::WavFormat::Pcm16?"pcm.wav":"float.wav");
      djfila::MultitrackWavRecorder recorder;
      QVERIFY(recorder.start(48000,fmt,{{"test",path.toStdString()}}));
      float block[256];
      std::fill_n(block,256,0.25f);
      recorder.pushStemStereo(0,block,block,256);
      recorder.stop();
      QFile original(path);
      QVERIFY(original.open(QIODevice::Append));
      QCOMPARE(original.write(QByteArray(17,0)),17);
      original.close();
      QString error;
      auto fixed=djfila::exportWavCopy(path,false,error);
      QVERIFY2(!fixed.isEmpty(),qPrintable(error));
      QFile copy(fixed);
      QVERIFY(copy.open(QIODevice::ReadOnly));
      QCOMPARE(copy.size(),original.size()-1);
      auto header=copy.read(44);
      QCOMPARE(qFromLittleEndian<quint32>(header.constData()+40),copy.size()-44);
      QVERIFY(djfila::exportWavCopy(path,false,error).isEmpty());
      auto normal=djfila::exportWavCopy(fixed,true,error);
      QFile normalized(normal);
      QVERIFY2(normalized.open(QIODevice::ReadOnly),qPrintable(error));
      QVERIFY(normalized.seek(44));
      auto sample=normalized.read(4);
      double value=fmt==djfila::WavFormat::Pcm16 ? qFromLittleEndian<qint16>(sample.constData())/32768. :
          std::bit_cast<float>(qFromLittleEndian<quint32>(sample.constData()));
      QVERIFY(std::abs(value-0.891251)<0.0001);
    }
  }
  void testProfile() {
    QString peaks(2400,QChar(48));
    for (int i=0;i<2400;++i) {
      int period=i<1200?50:40;
      int level=i<500 || i>=1800 ? 2 : 10;
      peaks[i]=QChar(48+level+(i%period==0?5:0));
    }
    auto profile=djfila::trackProfile(peaks,24);
    auto tempo=profile["tempo"].toList();
    QCOMPARE(tempo.size(),2);
    QCOMPARE(tempo[0].toMap()["bpm"].toDouble(),120.);
    QCOMPARE(tempo[1].toMap()["bpm"].toDouble(),150.);
    QCOMPARE(profile["drop"].toDouble(),5.);
    QCOMPARE(profile["breakdown"].toDouble(),18.);
    QVERIFY(djfila::trackProfile(QString(2400,QChar(48)),24)["tempo"].toList().isEmpty());
  }
  void testVocalAdvice() {
    djfila::VocalAdvisor voice;
    std::array<float,2400> samples{};
    voice.push(samples.data(),samples.size());
    QVERIFY(!voice.voiced);
    for (int hz:{110,220,330,440,8800}) {
      for (size_t i=0;i<samples.size();++i) samples[i]=0.15*std::sin(6.283185307*hz*i/48000.);
      voice.push(samples.data(),samples.size());
      if (hz>8000) { QVERIFY(voice.sibilance); QVERIFY(!voice.voiced); }
      else { QVERIFY(voice.voiced); QVERIFY(std::abs(voice.pitchHz-hz)<1.5); }
    }
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    QSignalSpy error(&studio,&djfila::StudioBackend::problem);
    QVERIFY(!studio.enableMicrophone(true,0));
    QVERIFY(error.first().first().toString().contains("Confirm"));
    QVERIFY(!studio.micConnected());
  }

  void testOutputPairIsolation() {
    auto engineStorage = std::make_unique<djfila::AudioEngine>();
    auto& engine = *engineStorage;
    engine.prepare(48000,256);
    djfila::HardwareCapabilities caps;
    caps.physicalOutputChannels=4;
    engine.setHardwareCapabilities(caps);
    std::vector<float> test(4096,0.15f);
    engine.loadDeckBuffer(0,test,test,120);
    engine.deck(0).playing=true;
    djfila::EngineAudioIoDevice io(&engine,nullptr,nullptr);
    io.startStream(256,4);
    io.beginDeckChange();
    const auto muted=io.read(256*4*4);
    io.endDeckChange();
    QCOMPARE(muted,QByteArray(4096,0));
    QCOMPARE(io.editConflicts.load(),quint64(1));
    io.inputActive=true;
    QVERIFY(!io.setPair(2,1,0.5f));
    QVERIFY(!io.setPair(1,3,0.5f));
    QVERIFY(!io.setPair(1,1,1.1f));
    for (int pass=0;pass<2;++pass) {
      if (pass) QVERIFY(io.setPair(1,1,0.5f));
      auto block=io.read(256*4*4);
      QCOMPARE(block.size(),4096);
      auto data=reinterpret_cast<const float*>(block.constData());
      float peak=0;
      for (int i=0;i<256;++i) {
        peak=std::max(peak,std::abs(data[4*i]));
        QCOMPARE(data[4*i+2],pass ? data[4*i]*0.5f : 0.f);
      }
      QVERIFY(peak>0.001f);
    }
    auto backendStorage = std::make_unique<djfila::StudioBackend>();
    auto& backend = *backendStorage;
    QCOMPARE(io.inputStarved.load(),quint64(512));
    QVERIFY(!backend.mapOutput(0,1,1,false));
  }
  void testNegotiatedDevicePcmAndSplitCue() {
    // 48 kHz engine remains fixed while the QIODevice transports 44.1 kHz
    // stereo Int16. Read in uneven blocks; timing and channel isolation survive.
    auto engineStorage = std::make_unique<djfila::AudioEngine>();
    auto& engine = *engineStorage;
    engine.prepare(48000,256);
    std::vector<float> test(60000), silence(test.size(),0.f);
    for (size_t i=0;i<test.size();++i) test[i]=0.15f*std::sin(6.283185307179586*997*i/48000.0);
    engine.loadDeckBuffer(0,test,silence,120);
    engine.deck(0).playing=true;
    djfila::EngineAudioIoDevice io(&engine,nullptr,nullptr);
    io.startStream(256,2,44100,djfila::DevicePcm::Int16);
    int positiveCrossings=0, last=0;
    for (int frames=0;frames<44100;) {
      const int n=std::min(251,44100-frames);
      const auto bytes=io.read(n*4);
      QCOMPARE(bytes.size(),n*4);
      for (int j=0;j<n;++j) {
        qint16 l=0;
        std::memcpy(&l,bytes.constData()+j*4,2);
        if (last<0 && l>=0) ++positiveCrossings;
        last=l;
      }
      frames+=n;
    }
    QVERIFY(std::abs(engine.deck(0).playhead-48000.0)<40.0);
    QVERIFY(std::abs(positiveCrossings-997)<3);
    io.stopStream();

    // Route split cue explicitly. Master has no cue bleed; the designated right
    // channel carries the private preview only when the user opts in.
    djfila::HardwareCapabilities caps;
    caps.physicalOutputChannels=2;
    engine.setHardwareCapabilities(caps);
    engine.deck(0).playhead=0;
    engine.deck(0).cuePreviewOnly=true;
    engine.deck(0).pfl=true;
    engine.setSplitCue(true,0.f);
    io.startStream(256,2);
    QVERIFY(!io.hasSplitCueRoute());
    io.setSplitCueOutput(true);
    QVERIFY(io.hasSplitCueRoute());
    auto bytes=io.read(256*2*4);
    QCOMPARE(bytes.size(),2048);
    float rightPeak=0;
    for (int i=0;i<256;++i) {
      float l,r;
      std::memcpy(&l,bytes.constData()+i*8,4);
      std::memcpy(&r,bytes.constData()+i*8+4,4);
      QCOMPARE(l,0.f);
      rightPeak=std::max(rightPeak,std::abs(r));
    }
    QVERIFY(rightPeak>0.001f);

    // Unsigned PCM silence must be 0x80, not a large DC step.
    io.stopStream();
    io.setSplitCueOutput(false);
    io.startStream(256,1,48000,djfila::DevicePcm::UInt8);
    io.beginDeckChange();
    auto muted=io.read(256);
    io.endDeckChange();
    QCOMPARE(muted,QByteArray(256,char(0x80)));
  }

  void testAndroidSinkFullRefillsKeepTransportTime() {
    using namespace djfila;
    QCOMPARE(outputTransportFrames(256,48000,false),256);
    QCOMPARE(outputTransportFrames(256,48000,true),1024);
    QCOMPARE(outputTransportFrames(256,44100,true),941);
    QCOMPARE(outputTransportFrames(2048,48000,true),2048);
    for (const int rate : {48000,44100}) {
      auto engineOwner=std::make_unique<AudioEngine>();
      auto& engine=*engineOwner;
      engine.prepare(48000,256);
      std::vector<float> tone(65000),zero(tone.size(),0.f);
      for (size_t i=0;i<tone.size();++i)
        tone[i]=0.15f*std::sin(6.283185307179586*997*i/48000.0);
      engine.loadDeckBuffer(0,tone,zero,120);
      engine.deck(0).playing=true;
      EngineAudioIoDevice io(&engine,nullptr,nullptr);
      const int buffer=outputTransportFrames(256,rate,true);
      io.startStream(256,2,rate,DevicePcm::Int16,buffer);
      QVERIFY(io.bytesAvailable()>=qint64(buffer)*4);
      // Qt Android directly enqueues the result of each read; oversize and
      // irregular requests must not be shortened to the DSP block size.
      constexpr int requests[]={1024,1536,257,4096,941};
      int positiveCrossings=0,last=0,block=0;
      for (int frames=0;frames<rate;) {
        const int n=std::min(requests[block++%5],rate-frames);
        const auto bytes=io.read(qint64(n)*4);
        QCOMPARE(bytes.size(),n*4);
        for(int j=0;j<n;++j) {
          qint16 l{},r{};
          std::memcpy(&l,bytes.constData()+j*4,2);
          std::memcpy(&r,bytes.constData()+j*4+2,2);
          QCOMPARE(r,qint16(0));
          if (last<0 && l>=0) ++positiveCrossings;
          last=l;
        }
        frames+=n;
      }
      QVERIFY(std::abs(engine.deck(0).playhead-48000.0)<40.0);
      QVERIFY(std::abs(positiveCrossings-997)<3);
      QCOMPARE(io.editConflicts.load(),quint64(0));
      io.stopStream();
      // Legacy non-transport mode still returns one bounded DSP block.
      io.startStream(256,2,48000,DevicePcm::Int16);
      QCOMPARE(io.read(1024*4).size(),256*4);
    }
  }

#ifdef Q_OS_WIN
  void testWindowsNativeEventSinkPacketAndEndpointFailure() {
    using namespace djfila;
    // Exercise the exact bounded refill helper used by the real event worker.
    QByteArray bytes(20000*4,0);
    int calls=0;qsizetype produced=0;bool bounded=true;
    QVERIFY(WindowsAudioSink::fillPacket([&](char* data,qint64 size) {
      ++calls;
      bounded=bounded && size<=16384*4;
      std::memset(data,0x34,size);
      produced+=size;
      return size;
    },bytes.data(),20000,4,false));
    QVERIFY(bounded);
    QCOMPARE(calls,2);
    QCOMPARE(produced,qsizetype(bytes.size()));
    QVERIFY(std::all_of(bytes.begin(),bytes.end(),[](char b){return b==0x34;}));
    QByteArray unsignedSilence(64,char(0));
    QVERIFY(!WindowsAudioSink::fillPacket([](char* data,qint64) {
      std::memset(data,0x11,4);return qint64(4);
    },unsignedSilence.data(),64,1,true));
    QCOMPARE(unsignedSilence.left(4),QByteArray(4,char(0x11)));
    QCOMPARE(unsignedSilence.mid(4),QByteArray(60,char(0x80)));

    // Verify native worker lifecycle opens no default endpoint on failure.
    QAudioFormat format;
    format.setSampleRate(48000);format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);
    WindowsAudioSink sink(QStringLiteral("PHANTOM-NONEXISTENT-ENDPOINT-FOR-TEST"),format);
    sink.setBufferSize(1024*4);
    std::atomic<int> pulls{0};
    sink.start([&](char*,qint64 size){++pulls;return size;},1024*4);
    QCOMPARE(sink.state(),QtAudio::StoppedState);
    QCOMPARE(sink.error(),QtAudio::OpenError);
    QVERIFY(!sink.nativeErrorText().isEmpty());
    QCOMPARE(pulls.load(),0);
    sink.stop();
    QCOMPARE(sink.bufferSize(),qsizetype(0));
    qInfo() << "[WINDOWS-EVENT] bounded native packet refills and no endpoint fallback passed; physical audio not tested";
  }
#endif

  void testWindowsTransportFillsAvailableWasapiFrames() {
    using namespace djfila;
    QCOMPARE(windowsSharedBufferDuration(213334,100000),213334LL);
    QCOMPARE(windowsSharedBufferDuration(213334,200000),400000LL);
    QCOMPARE(windowsSharedBufferDuration(213334,800000),1000000LL);
    QCOMPARE(windowsDevicePeriodFrames(200000,48000),960LL);
    QCOMPARE(windowsDevicePeriodFrames(200000,44100),882LL);
    QVERIFY(!windowsEmptyPaddingUnderrun(960,0,960));
    QVERIFY(windowsEmptyPaddingUnderrun(1920,0,960));
    QVERIFY(!windowsEmptyPaddingUnderrun(1920,1,960));
    QVERIFY(windowsEmptyPaddingUnderrun(960,0,0));
    QCOMPARE(windowsOutputTransportFrames(128,48000),1024);
    QCOMPARE(windowsOutputTransportFrames(256,48000),1024);
    QCOMPARE(windowsOutputTransportFrames(256,44100),941);
    QCOMPARE(windowsOutputTransportFrames(2048,48000),2048);
    for (const int rate : {44100,48000}) for (const int selected : {256,2048}) {
      auto engine=std::make_unique<AudioEngine>();
      engine->prepare(48000,AudioOutputAdapter::kMaxBlock);
      std::vector<float> tone(65000),zero(tone.size(),0.f);
      for(size_t i=0;i<tone.size();++i)
        tone[i]=0.15f*std::sin(6.283185307179586*997*i/48000.0);
      engine->loadDeckBuffer(0,tone,zero,120);
      engine->deck(0).playing=true;
      EngineAudioIoDevice io(engine.get(),nullptr,nullptr);
      const int packet=windowsOutputTransportFrames(selected,rate);
      io.startStream(selected,2,rate,DevicePcm::Int16,packet);
      QCOMPARE(io.bytesAvailable(),qint64(packet)*4);
      // Qt 6.8 WASAPI reads min(bytesFree, bytesAvailable) once per timer
      // cycle. Model variable free buffer space rather than fixed DSP blocks.
      constexpr int freeFrames[]={2048,333,768,31,1536,4096};
      int last=0,crossings=0,step=0;
      for(int produced=0;produced<rate;) {
        const int free=std::min(freeFrames[step++%6],rate-produced);
        const qint64 request=std::min(qint64(free)*4,io.bytesAvailable());
        QCOMPARE(request,qint64(std::min(free,packet))*4);
        const auto bytes=io.read(request);
        QCOMPARE(qint64(bytes.size()),request);
        for(int i=0;i<bytes.size()/4;++i) {
          qint16 l{},r{};
          std::memcpy(&l,bytes.constData()+i*4,2);
          std::memcpy(&r,bytes.constData()+i*4+2,2);
          QCOMPARE(r,qint16(0));
          if(last<0 && l>=0) ++crossings;
          last=l;
        }
        produced+=int(bytes.size()/4);
      }
      QCOMPARE(io.refillFrames.load(),quint64(rate));
      QCOMPARE(io.editConflicts.load(),quint64(0));
      QVERIFY(std::abs(engine->deck(0).playhead-48000.0)<40.0);
      QVERIFY(std::abs(crossings-997)<3);
      io.stopStream();
    }
  }

  void testAndroidSinkWorkerRunsWhileGuiBlocked() {
    using namespace djfila;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto aPath=dir.filePath("deck-a.wav"),bPath=dir.filePath("deck-b.mp3");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=437:duration=12:sample_rate=44100",aPath}),0);
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=719:duration=12:sample_rate=48000","-q:a","3",bPath}),0);
    Media a(aPath),b(bPath);
    QVERIFY(a.prepare());
    QVERIFY(b.prepare());
    a.start();b.start();
    auto engine=std::make_unique<AudioEngine>();
    engine->prepare(48000,256);
    engine->loadDeckBuffer(0,{}, {},120);
    engine->loadDeckBuffer(1,{}, {},120);
    engine->deck(0).stream=&a;
    engine->deck(1).stream=&b;
    engine->deck(0).playing=true;
    engine->deck(1).playing=true;
    EngineAudioIoDevice io(engine.get(),nullptr,nullptr);
    constexpr int rate=44100;
    const int packetFrames=outputTransportFrames(256,rate,true);
    constexpr int packetCount=430; // >9s, crosses actual 8-second decode windows
    const auto packetBytes=qint64(packetFrames)*4;
    io.startStream(256,2,rate,DevicePcm::Int16,packetFrames);
    io.setRealtimeActive(true);
    QSemaphore finished;
    AudioSinkWorker worker;
    QTimer* tick=nullptr;
    AudioWorkerPullDevice* source=nullptr;
    int pulls=0,shortReads=0,silentPackets=0;
    bool onAudioThread=false;
    auto* guiThread=QThread::currentThread();
    worker.invoke([&] {
      source=new AudioWorkerPullDevice([&](char* out,qint64 bytes) {
        onAudioThread=QThread::currentThread()!=guiThread;
        return io.pullTransport(out,bytes);
      },packetBytes);
      source->setParent(worker.context());
      tick=new QTimer(worker.context());
      tick->setTimerType(Qt::PreciseTimer);
      QObject::connect(tick,&QTimer::timeout,tick,[&] {
        const auto out=source->read(packetBytes);
        if (out.size()!=packetBytes) ++shortReads;
        bool nonzero=false;
        for (char byte:out) if (byte!=0) {nonzero=true;break;}
        if (!nonzero) ++silentPackets;
        if (++pulls==packetCount) {tick->stop();finished.release();}
      });
      tick->start(20);
    });
    // No GUI events processed: models database, QML or media-picker stalls.
    // The actual pull adapter and both streaming decoders must keep running.
    const bool completed=finished.tryAcquire(1,25000);
    worker.invoke([&] {delete tick;delete source;});
    io.stopStream();
    QVERIFY2(completed,"The dedicated audio event loop stopped during a GUI stall");
    QVERIFY(onAudioThread);
    QCOMPARE(pulls,packetCount);
    QCOMPARE(shortReads,0);
    QCOMPARE(silentPackets,0);
    QCOMPARE(a.stalls.load(),quint64(0));
    QCOMPARE(b.stalls.load(),quint64(0));
    QCOMPARE(io.editConflicts.load(),quint64(0));
    QCOMPARE(io.refillFrames.load(),quint64(packetFrames)*packetCount);
    const double expected=double(packetFrames)*packetCount*48000.0/rate;
    for (int deck=0;deck<2;++deck)
      QVERIFY(std::abs(engine->deck(deck).playhead-expected)<40.0);
  }

  void testSupersededQueuedDeckLoadsSkipDecodeAndAnalysis() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto input=folder.filePath("source.wav");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
        "sine=frequency=431:duration=2:sample_rate=48000",input}),0);
    QStringList paths;
    for(int i=0;i<10;++i) {
      const auto path=folder.filePath(QString("request-%1.wav").arg(i));
      QVERIFY(QFile::copy(input,path));
      paths.append(QFileInfo(path).canonicalFilePath());
    }
    QSemaphore gate;
    auto studioStorage=std::make_unique<djfila::StudioBackend>();
    auto& studio=*studioStorage;
    QSignalSpy loaded(&studio,&djfila::StudioBackend::loaded);
    studio.pool_.setMaxThreadCount(1);
    studio.pool_.start([&gate]{gate.acquire();});
    // All ten requests are queued before the decoder can start. A stale
    // queued request must never allocate its PCM windows or analyze the track.
    bool accepted=true;
    for(const auto& path:paths) accepted=studio.openTrack(0,path) && accepted;
    gate.release();
    QVERIFY(accepted);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,15000);
    QCOMPARE(studio.state(0).value("name").toString(),QStringLiteral("request-9.wav"));
    const auto cache=studio.smartEngine().listCachedTracks();
    for(int i=0;i<paths.size();++i) {
      const auto path=paths[i].toStdString();
      const bool cached=std::any_of(cache.begin(),cache.end(),
          [&path](const auto& entry){return entry.trackId==path;});
      QCOMPARE(cached,i==paths.size()-1);
    }
  }

  void testPeriodicRecoveryWriterStallKeepsGuiResponsive() {
    QTemporaryDir dir;QVERIFY(dir.isValid());
    auto gate=std::make_shared<QSemaphore>();
    std::atomic<int> writes{0};
    std::atomic<bool> entered{false};
    djfila::SessionRecovery recovery(dir.path(),[&](const QString& path,const QByteArray& bytes) {
      if (++writes==2) {entered=true;gate->acquire();}
      QSaveFile file(path);
      return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
    });
    struct Release {std::shared_ptr<QSemaphore> gate;bool pending=true;void unblock(){if(pending){pending=false;gate->release();}}~Release(){unblock();}} release{gate};
    QVERIFY(recovery.begin());
    auto studioStorage=std::make_unique<djfila::StudioBackend>();auto& studio=*studioStorage;
    QVERIFY(studio.loadDemoTracks());studio.perform({{"id",0},{"op","play"},{"value",1}});
    QQmlApplicationEngine engine;engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
    window->resize(390,844);window->setProperty("splashVisible",false);QTest::qWait(100);
    auto findVisual=[](auto&& self,QQuickItem* item,const QString& name)->QQuickItem*{
      if(!item)return nullptr;if(item->objectName()==name)return item;
      for(auto* child:item->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto* live=findVisual(findVisual,window->contentItem(),"phantomOriginalLive");
    auto* hub=findVisual(findVisual,window->contentItem(),"phantomMixerHubButton");
    QVERIFY(live&&hub);QVERIFY(live->setProperty("touchMixer",true));
    auto& io=studio.audioIo();io.startStream(256,2,48000,djfila::DevicePcm::Int16,2048);io.setRealtimeActive(true);
    std::atomic<bool> stopped{false};
    std::thread audio([&]{
      QByteArray packet(2048*4,0);
      while(!stopped.load()){io.pullTransport(packet.data(),packet.size());std::this_thread::sleep_for(std::chrono::milliseconds(43));}
    });
    struct Stop {std::atomic<bool>& stopped;std::thread& thread;~Stop(){stopped=true;if(thread.joinable())thread.join();}} stop{stopped,audio};
    auto decks=[&](double frame){return QVariantList{QVariantMap{{"id",0},{"path",dir.filePath("track.wav")},
      {"count",480000},{"frame",frame},{"rate",1.0},{"keyLock",false}}};};
    QVERIFY(recovery.scheduleCheckpoint(decks(100),{}));
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(),1000);
    const auto before=studio.state(0).value("frame").toLongLong();
    int heartbeats=0;QTimer heartbeat;heartbeat.setInterval(40);
    connect(&heartbeat,&QTimer::timeout,this,[&]{++heartbeats;});heartbeat.start();
    for (int n=2;n<=4;++n) QVERIFY(recovery.scheduleCheckpoint(decks(n*100),{}));
    // The writer stays blocked for >5s while Qt processes real input events.
    auto* touch=QTest::createTouchDevice();
    const auto point=hub->mapToScene(hub->boundingRect().center()).toPoint();
    QTest::touchEvent(window,touch).press(0,point,window);
    QTest::touchEvent(window,touch).release(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("hubOpen").toBool(),1000);
    QTest::qWait(5200);
    QVERIFY(heartbeats>60);
    QVERIFY(studio.state(0).value("frame").toLongLong()>before);
    QVERIFY(studio.state(0).value("playing").toBool());
    QCOMPARE(writes.load(),2);
    release.unblock();recovery.flushCheckpoints();
    QCOMPARE(writes.load(),3); // first, active, only newest queued
    stopped=true;audio.join();io.setRealtimeActive(false);io.stopStream();
    djfila::SessionRecovery simulatedExit(dir.path());QVERIFY(simulatedExit.begin());
    QVERIFY(simulatedExit.pending());
    QCOMPARE(simulatedExit.pendingDecks().first().toMap().value("frame").toDouble(),400.);
    QVERIFY(!simulatedExit.markClean()); // unresolved original never overwritten
    QVERIFY(recovery.markClean());
    QVERIFY(!recovery.scheduleCheckpoint(decks(500),{}));
    djfila::SessionRecovery clean(dir.path());QVERIFY(clean.begin());QVERIFY(!clean.pending());
  }

  void testRecoveryCheckpointAndLocalReport() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto privatePath=dir.filePath("private-song.wav");
    const QVariantList decks{QVariantMap{{"id",0},{"path",privatePath},{"count",96000},
      {"frame",32000},{"rate",1.37},{"keyLock",true}}};
    const QVariantMap diag{{"controlQueueRejected",17},{"outputError","private device / account"},
      {"lastTempoDeck",0},{"lastTempoRate",1.37}};
    auto read=[](const QString& path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{}; };
    const auto checkpoint=dir.filePath("session-v1.json");
    djfila::SessionRecovery first(dir.path());
    QVERIFY(first.begin());
    QVERIFY(first.checkpoint(decks,diag));
    const auto initial=read(checkpoint);
    QVERIFY(!initial.isEmpty());
    djfila::SessionRecovery restarted(dir.path());
    QVERIFY(restarted.begin());
    QVERIFY(restarted.pending());
    QVERIFY(restarted.readable());
    QCOMPARE(restarted.pendingDecks().first().toMap().value("path").toString(),privatePath);
    QVERIFY(!restarted.checkpoint({},{}));
    QVERIFY(!restarted.markClean());
    QCOMPARE(read(checkpoint),initial);
    restarted.setExitReason("native crash");
    QVERIFY(restarted.report().contains("native crash"));
    QVERIFY(restarted.report().contains("controlQueueRejected: 17"));
    QVERIFY(!restarted.report().contains(privatePath));
    QVERIFY(!restarted.report().contains("private-song"));
    QVERIFY(!restarted.report().contains("private device"));
    // A second unclean/restarted run does not lose the original.
    djfila::SessionRecovery secondRestart(dir.path());
    QVERIFY(secondRestart.begin());
    QVERIFY(secondRestart.pending());
    QCOMPARE(read(checkpoint),initial);
    QVERIFY(secondRestart.resolve({},{}));
    QVERIFY(secondRestart.markClean());
    djfila::SessionRecovery cleanRestart(dir.path());
    QVERIFY(cleanRestart.begin());
    QVERIFY(!cleanRestart.pending());
    QVERIFY(!cleanRestart.report().isEmpty());
    // Corruption/unsupported schema must never cause automatic replacement.
    QFile malformed(checkpoint);
    QVERIFY(malformed.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QCOMPARE(malformed.write("{not json"),qint64(9));
    malformed.close();
    djfila::SessionRecovery corrupt(dir.path());
    QVERIFY(corrupt.begin());
    QVERIFY(corrupt.pending());
    QVERIFY(!corrupt.readable());
    QVERIFY(corrupt.pendingDecks().isEmpty());
    QVERIFY(!corrupt.checkpoint(decks,diag));
    QVERIFY(!corrupt.markClean());
    QCOMPARE(read(checkpoint),QByteArray("{not json"));
    QVERIFY(corrupt.resolve({},{}));
    QVERIFY(!corrupt.pending());
  }

  void testRestoreTracksPausedAndNeutral() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto a=dir.filePath("restore-a.wav"),b=dir.filePath("restore-b.wav");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=431:duration=3:sample_rate=48000",a}),0);
    QVERIFY(QFile::copy(a,b));
    const auto recoveryDir=dir.filePath("recovery");
    djfila::SessionRecovery previous(recoveryDir);
    QVERIFY(previous.begin());
    const QVariantList saved{QVariantMap{{"id",0},{"path",a},{"count",144000},{"frame",36000},{"rate",1.5},{"keyLock",true}},
      QVariantMap{{"id",1},{"path",b},{"count",144000},{"frame",54000},{"rate",0.8},{"keyLock",true}}};
    QVERIFY(previous.checkpoint(saved,{{"lastTempoRate",1.5}}));
    djfila::SessionRecovery restart(recoveryDir);
    auto studio=std::make_unique<djfila::StudioBackend>();
    studio->attachRecovery(&restart);
    QVERIFY(studio->recoveryInfo().value("pending").toBool());
    QCOMPARE(studio->state(0).value("count").toLongLong(),0LL);
    QSignalSpy loaded(studio.get(),&djfila::StudioBackend::loaded);
    QVERIFY(studio->restoreRecovery());
    studio->cancelRecoveryRestore();
    studio->pool_.waitForDone();
    QCoreApplication::processEvents();
    QVERIFY(restart.pending());
    QCOMPARE(loaded.count(),0);
    QCOMPARE(studio->state(0).value("count").toLongLong(),0LL);
    QVERIFY(studio->restoreRecovery());
    QTRY_VERIFY_WITH_TIMEOUT(!restart.pending(),15000);
    QCOMPARE(loaded.count(),2);
    for (int id=0;id<2;++id) {
      const auto state=studio->state(id);
      QVERIFY(!state.value("playing").toBool());
      QVERIFY(!state.value("keyLock").toBool());
      QVERIFY(!state.value("pfl").toBool());
      QCOMPARE(state.value("speed").toDouble(),1.0);
      QCOMPARE(state.value("frame").toLongLong(),id==0?36000LL:54000LL);
    }
    QVERIFY(!studio->audioIo().isOpen());
    QVERIFY(!studio->automix());
    QVERIFY(!studio->recording());
    QVERIFY(!studio->micConnected());
    QVERIFY(!studio->recoveryInfo().value("report").toString().contains(a));
  }

  void testRecoveryMissingTrackRetainsCheckpoint() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    djfila::SessionRecovery seed(dir.path());
    QVERIFY(seed.begin());
    QVERIFY(seed.checkpoint({QVariantMap{{"id",1},{"path",dir.filePath("missing.wav")},
      {"count",100},{"frame",12},{"rate",1.0},{"keyLock",false}}},{}));
    djfila::SessionRecovery next(dir.path());
    auto studio=std::make_unique<djfila::StudioBackend>();
    studio->attachRecovery(&next);
    QVERIFY(next.pending());
    QVERIFY(!studio->restoreRecovery());
    QVERIFY(next.pending());
    QVERIFY(studio->recoveryInfo().value("status").toString().contains("unavailable"));
    QVERIFY(!studio->state(1).value("playing").toBool());
    QVERIFY(studio->discardRecovery());
    QVERIFY(!next.pending());
  }

  void testLoadedTempoUnknownAndLaterWindowRecovery() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Actual file/decoder/SmartEngine/StudioBackend loading, including
    // 44.1 kHz source normalization to the 48 kHz transport clock.
    auto writeFile=[&](const QString& name,int seconds,double bpm,double intro,int rhythm=0)->QString {
      const auto path=dir.filePath(name);
      QFile file(path);
      if (!file.open(QIODevice::WriteOnly)) return {};
      constexpr int rate=44100;
      const int frames=seconds*rate;
      const quint32 bytes=quint32(frames*4);
      QDataStream stream(&file);stream.setByteOrder(QDataStream::LittleEndian);
      stream.writeRawData("RIFF",4);stream<<quint32(36+bytes);
      stream.writeRawData("WAVEfmt ",8);
      stream<<quint32(16)<<quint16(1)<<quint16(2)<<quint32(rate)<<quint32(rate*4)<<quint16(4)<<quint16(16);
      stream.writeRawData("data",4);stream<<bytes;
      QByteArray pcm(qsizetype(bytes),0);
      for (int i=0;i<frames;++i) {
        const double t=double(i)/rate;
        if (!(bpm>0.) || t<intro) continue;
        const double phase=std::fmod(t-intro+.137,60./bpm);
        const double sample=rhythm==2 ? .38*std::sin(6.283185307179586*110*t)+.08*std::exp(-phase*45)*std::sin(6.283185307179586*2200*phase)
            : rhythm==1 ? .26*std::sin(6.283185307179586*392*t)+.18*std::sin(6.283185307179586*523.25*t)+.13*std::sin(6.283185307179586*659.25*t)+.12*std::exp(-phase*32)*std::sin(6.283185307179586*65*phase)
            : 18000./32767.*std::exp(-phase*30)*std::sin(6.283185307179586*60*phase);
        const qint16 v=qint16(std::lround(32767.*sample));
        qToLittleEndian(v,pcm.data()+4*i);qToLittleEndian(v,pcm.data()+4*i+2);
      }
      return file.write(pcm)==pcm.size() ? path : QString();
    };
    const auto longIntro=writeFile("later128.wav",30,128.,11.);
    const auto silent=writeFile("silent.wav",3,0.,0.);
    const auto actual120=writeFile("actual120.wav",8,120.,0.);
    const auto dense=writeFile("dense128.wav",8,128.,0.,true);
    QVERIFY(!dense.isEmpty());
    QVERIFY(!longIntro.isEmpty() && !silent.isEmpty() && !actual120.isEmpty());
    auto storage=std::make_unique<djfila::StudioBackend>();
    auto& studio=*storage;
    auto blocker=std::make_shared<QSemaphore>();
    studio.indexer_.start([blocker]{blocker->acquire();});
    struct Unblock {
      std::shared_ptr<QSemaphore> semaphore;bool pending=true;
      void release(){if(pending){pending=false;semaphore->release();}}
      ~Unblock(){release();}
    } unblock{blocker};
    QSignalSpy loaded(&studio,&djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0,longIntro));
    QVERIFY(studio.openTrack(1,silent));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,15000);
    // No fallback 120 is displayed or used for unknown-grid sync/loop.
    QCOMPARE(studio.state(0).value("bpm").toDouble(),0.);
    QCOMPARE(studio.state(1).value("bpm").toDouble(),0.);
    QVERIFY(studio.state(0).value("bpmPending").toBool());
    QVERIFY(!studio.state(0).value("bpmKnown").toBool());
    QCOMPARE(studio.deckTransportState(0).value("bpmState").toString(),QString("pending"));
    QCOMPARE(studio.deckTransportState(1).value("bpmState").toString(),QString("unknown"));
    QQmlApplicationEngine qml;qml.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    qml.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    qml.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY(!qml.rootObjects().isEmpty());
    auto* win=qobject_cast<QQuickWindow*>(qml.rootObjects().first());QVERIFY(win);
    win->setProperty("splashVisible",false);win->setProperty("activeWorkspace",0);win->resize(390,844);win->show();
    // Mirror the proven Hub touch fixture: QML text bindings can already
    // be correct before the first exposed/polished frame and hit geometry.
    QTRY_VERIFY_WITH_TIMEOUT(win->isExposed(),1500);
    QTest::qWait(1100);
    (void)win->grabWindow();
    QTest::qWait(40);
    auto findVisual=[](auto&& self,QQuickItem* item,const QString& name)->QQuickItem* {
      if(!item)return nullptr;if(item->objectName()==name)return item;
      for(auto* child:item->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto* liveForHit=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomOriginalLive"));
    QVERIFY(liveForHit);
    QVERIFY(!liveForHit->property("externalModalOpen").toBool());
    QVERIFY(!liveForHit->property("hubOpen").toBool());
    auto* bpmA=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomDeckBpm0"));
    auto* bpmB=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomDeckBpm1"));
    QVERIFY(bpmA&&bpmB);
    auto* syncA=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomDeckSync0"));
    auto* syncB=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomDeckSync1"));
    QVERIFY(syncA&&syncB);
    auto* touch=QTest::createTouchDevice();
    auto tap=[&](QQuickItem* item) -> bool {
      QSignalSpy clicked(item,SIGNAL(clicked()));
      const QPoint p=item->mapToScene(item->boundingRect().center()).toPoint();
      qInfo() << "Sync touch target" << item->objectName() << "scene" << p
              << "item size" << item->width() << item->height()
              << "window" << win->size() << "exposed" << win->isExposed()
              << "visible" << item->isVisible() << "enabled" << item->isEnabled();
      if (!clicked.isValid() || !win->isExposed() || !QRect(QPoint(0,0),win->size()).contains(p) ||
          item->width()<=0 || item->height()<=0 || !item->isVisible() || !item->isEnabled()) return false;
      QTest::touchEvent(win,touch).press(0,p,win);
      QTest::qWait(35);
      qInfo() << "Sync touch pressed" << item->property("pressed").toBool() << "down" << item->property("down").toBool();
      QTest::touchEvent(win,touch).release(0,p,win);
      QTest::qWait(35);
      qInfo() << "Sync touch clicked" << clicked.count();
      return clicked.count()==1;
    };
    QTRY_COMPARE_WITH_TIMEOUT(bpmA->property("text").toString(),QStringLiteral("Analyzing…"),1500);
    QTRY_COMPARE_WITH_TIMEOUT(bpmB->property("text").toString(),QStringLiteral("BPM unknown"),1500);
    QSignalSpy syncProblem(&studio,&djfila::StudioBackend::problem);
    for (int i=0;i<2;++i) {
      auto* button=i==0?syncA:syncB;
      QVERIFY(button->isVisible() && button->isEnabled());
      const auto oldRate=studio.deckTransportState(i).value("speed").toDouble();
      const int previous=syncProblem.count();
      QVERIFY2(tap(button),"Real touch did not activate the mapped Sync button; inspect scene/press/click diagnostics");
      QTRY_VERIFY_WITH_TIMEOUT(syncProblem.count()>previous,1500);
      QVERIFY(syncProblem.last().at(0).toString().contains(i==0?"Deck A BPM is analyzing":"Deck B BPM is unknown"));
      QCOMPARE(studio.deckTransportState(i).value("speed").toDouble(),oldRate);
      QCOMPARE(studio.deckSyncState(i).value("state").toInt(),0);
    }
    QVERIFY(!studio.halfBpm(0));
    studio.perform({{"id",0},{"op","loop"},{"k",4}});
    QVERIFY(!studio.state(0).value("loop").toBool());
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),0);
    auto& io=studio.audioIo();
    io.startStream(256,2,48000,djfila::DevicePcm::Int16,2048);
    io.setRealtimeActive(true);
    studio.perform({{"id",0},{"op","play"},{"value",1}});
    QByteArray packet(2048*4,0);
    QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
    const auto before=studio.state(0).value("frame").toLongLong();
    QVERIFY(studio.state(0).value("playing").toBool());
    unblock.release();
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("bpmKnown").toBool(),15000);
    QVERIFY(std::abs(studio.state(0).value("bpm").toDouble()-128.)<1.);
    QCOMPARE(studio.deckTransportState(0).value("bpmState").toString(),QString("known"));
    QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
    QVERIFY(studio.state(0).value("frame").toLongLong()>before);
    QVERIFY(studio.state(0).value("playing").toBool());
    QVERIFY(std::abs(studio.audioEngine().deck(0).bpm-128.)<1.);
    QCOMPARE(studio.state(1).value("bpm").toDouble(),0.);
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),0);
    QCOMPARE(io.rejectedControls(),quint64(0));
    io.setRealtimeActive(false);io.stopStream();
    studio.perform({{"id",0},{"op","play"},{"value",0}});
    QVERIFY(studio.correctGrid(0,126.,0.));
    QVERIFY(studio.openTrack(0,longIntro));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,15000);
    QCOMPARE(studio.state(0).value("bpm").toDouble(),126.);
    QVERIFY(studio.state(0).value("gridConfirmed").toBool());
    QVERIFY(studio.openTrack(1,actual120));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),4,15000);
    QVERIFY(studio.state(1).value("bpmKnown").toBool());
    QVERIFY(std::abs(studio.state(1).value("bpm").toDouble()-120.)<1.);
    QVERIFY(studio.openTrack(1,dense));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),5,15000);
    QCOMPARE(studio.deckTransportState(1).value("bpmState").toString(),QString("known"));
    QVERIFY(std::abs(studio.deckTransportState(1).value("bpm").toDouble()-128.)<1.);
    QVERIFY(!studio.deckTransportState(1).value("gridConfirmed").toBool());
    bool found=false;
    for(const auto& item:studio.libraryEntries()) {
      const auto row=item.toMap();
      if(row["path"].toString()==dense){found=true;QVERIFY(std::abs(row["bpm"].toDouble()-128.)<1.);}
    }
    QVERIFY(found);
    QTRY_VERIFY_WITH_TIMEOUT(bpmB->property("text").toString().endsWith(" BPM") &&
      std::abs(bpmB->property("text").toString().section(' ',0,0).toDouble()-128.)<1.,2000);
    auto* live=findVisual(findVisual,win->contentItem(),QStringLiteral("phantomOriginalLive"));QVERIFY(live);
    const auto effective=[&](int d) {
      const auto st=studio.deckTransportState(d);
      return st.value("bpm").toDouble()*st.value("speed").toDouble();
    };
    struct SyncIoGuard {
      djfila::EngineAudioIoDevice& io;
      ~SyncIoGuard() { io.setRealtimeActive(false); io.stopStream(); }
    } syncIoGuard{io};
    for (bool playing : {false,true}) {
      if (playing) {
        io.startStream(256,2,48000,djfila::DevicePcm::Int16,2048);
        io.setRealtimeActive(true);
        studio.perform({{"id",0},{"op","play"},{"value",1}});
        studio.perform({{"id",1},{"op","play"},{"value",1}});
        QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
      }
      QVERIFY(studio.deckTransportState(0).value("playing").toBool()==playing);
      QVERIFY(studio.deckTransportState(1).value("playing").toBool()==playing);
      for (const QSize size : {QSize(390,844),QSize(844,390),QSize(1200,780)}) {
        win->resize(size);QTest::qWait(100);(void)win->grabWindow();QTest::qWait(40);
        for (int i=0;i<2;++i) {
          const auto suffix=QString::number(i);
          auto* title=findVisual(findVisual,live,QStringLiteral("phantomDeckTitleRegion")+suffix);
          auto* platterBpm=findVisual(findVisual,live,QStringLiteral("phantomPlatterBpm")+suffix);
          auto* header=i==0?bpmA:bpmB;
          auto* button=i==0?syncA:syncB;
          QVERIFY(title&&platterBpm&&header->isVisible()&&platterBpm->isVisible()&&button->isVisible()&&button->isEnabled());
          QVERIFY(header->width()+0.5>=header->implicitWidth());
          const double titleLeft=title->mapToScene(QPointF()).x();
          const double bpmLeft=header->mapToScene(QPointF()).x();
          QVERIFY(titleLeft+title->width()<=bpmLeft+0.5 || bpmLeft+header->width()<=titleLeft+0.5);
          studio.perform({{"id",i},{"op","tempo"},{"value",0.94}});
          if (playing) QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.deckTransportState(i).value("speed").toDouble()-.94)<.001,1500);
          QVERIFY2(tap(button),"Real touch did not activate the mapped Sync button; inspect scene/press/click diagnostics");
          if (playing) QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(effective(i)-effective(1-i))<.15,1500);
          QTRY_VERIFY_WITH_TIMEOUT(studio.deckSyncState(i).value("state").toInt()>=1,1500);
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(header->property("text").toString().section(' ',0,0).toDouble()-effective(i))<.11,1500);
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(platterBpm->property("text").toString().toDouble()-effective(i))<.11,1500);
          if (playing) {
            const auto partnerBefore=studio.deckTransportState(1-i).value("frame").toLongLong();
            QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
            QVERIFY(studio.deckTransportState(1-i).value("frame").toLongLong()>partnerBefore);
            QVERIFY(studio.deckTransportState(i).value("playing").toBool());
          }
        }
      }
    }
    io.setRealtimeActive(false);io.stopStream();
    studio.perform({{"id",0},{"op","play"},{"value",0}});
    studio.perform({{"id",1},{"op","play"},{"value",0}});
    QVariant label;QVariant unscanned=QVariantMap{{"name","Metadata only"}};
    QVERIFY(QMetaObject::invokeMethod(live,"libraryBpmText",Q_RETURN_ARG(QVariant,label),Q_ARG(QVariant,unscanned)));
    QCOMPARE(label.toString(),QStringLiteral("BPM not analyzed"));

    // Exercise the actual load/refinement/display path with no cache row.
    // The fresh fixture carries upper percussion beneath a sustained bass
    // only in a later window. Neither the v5 broadband nor bass envelope
    // establishes its actual rhythm.
    auto cacheMissing=writeFile("cache-missing-upper128.wav",30,128.,11.,2);
    QVERIFY(!cacheMissing.isEmpty());
    // The preceding playing Sync gestures may have triggered the real 5s
    // pressure cooldown. Start from an explicitly queued state, not a race
    // between load completion and the pressure timer. Keep a real indexer
    // barrier entered before open, so no refinement can outrun the test.
    studio.setConcertMode(true);
    auto gate=std::make_shared<QSemaphore>();
    auto gateEntered=std::make_shared<QSemaphore>();
    studio.indexer_.start([gate,gateEntered]{gateEntered->release();gate->acquire();},2);
    Unblock releaseCache{gate};
    QTRY_VERIFY_WITH_TIMEOUT(gateEntered->available()==1,15000);
    auto logTempoState=[&](const QString& stage) {
      const auto state=studio.deckTransportState(0);
      const auto& meta=studio.deckMeta_[0];
      qInfo() << "Cache-missing BPM fixture" << stage << state.value("bpmState")
              << "bpm" << state.value("bpm") << "pending" << meta.tempoRefinementPending
              << "done" << meta.tempoRefinementDone << "cursor" << meta.tempoRefinementCursor
              << "pause" << studio.pauseIndex_.load() << "cooldown" << studio.cooldownTicks_
              << "pressure" << studio.lastPressure_ << "concert" << studio.concertMode_
              << "background" << studio.platformBackground_
              << "recording" << studio.recorder_.active()
              << "generation" << meta.tempoGeneration << studio.generation_[0].load()
              << "frames" << state.value("count");
    };
    QVERIFY(studio.openTrack(0,cacheMissing));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),6,15000);
    logTempoState(QStringLiteral("fresh load (forced queued)"));
    QCOMPARE(studio.deckTransportState(0).value("bpmState").toString(),QString("queued"));
    QVERIFY(!studio.state(0).value("bpmKnown").toBool());
    const auto& opening=studio.deckMeta_[0];
    QCOMPARE(opening.tempoGeneration,studio.generation_[0].load());
    QCOMPARE(QFileInfo(opening.path).canonicalFilePath(),QFileInfo(cacheMissing).canonicalFilePath());
    QVERIFY(studio.sources_[0] && studio.sources_[0]->frames()>djfila::Media::chunk);
    QCOMPARE(opening.smart.bpm,0.);
    QVERIFY(!opening.smart.manualOverride);
    // Prove that decoding created a fresh exact-signature unresolved opening
    // row before simulating failed storage. No stale/manual row is deleted.
    sqlite3_stmt* openingRow=nullptr;
    QCOMPARE(sqlite3_prepare_v2(studio.catalog_,"SELECT bpm,bpm_conf,signature,manual_override FROM smart_analysis WHERE track_id=?;",-1,&openingRow,nullptr),SQLITE_OK);
    sqlite3_bind_text(openingRow,1,opening.smart.trackId.c_str(),-1,SQLITE_TRANSIENT);
    const int openingResult=sqlite3_step(openingRow);
    const double cachedBpm=openingResult==SQLITE_ROW?sqlite3_column_double(openingRow,0):-1.;
    const double cachedConfidence=openingResult==SQLITE_ROW?sqlite3_column_double(openingRow,1):-1.;
    const auto* rawSignature=openingResult==SQLITE_ROW?sqlite3_column_text(openingRow,2):nullptr;
    const QString cachedSignature=rawSignature?QString::fromUtf8(reinterpret_cast<const char*>(rawSignature)):QString();
    const int cachedManual=openingResult==SQLITE_ROW?sqlite3_column_int(openingRow,3):-1;
    sqlite3_finalize(openingRow);
    qInfo() << "Cache-missing opening row" << openingResult << cachedBpm << cachedConfidence << cachedManual
            << "signature matches" << (cachedSignature==QString::fromStdString(opening.smart.signature));
    QCOMPARE(openingResult,SQLITE_ROW);
    QCOMPARE(cachedBpm,0.);
    QVERIFY(cachedConfidence<0.38);
    QCOMPARE(cachedManual,0);
    QCOMPARE(cachedSignature,QString::fromStdString(opening.smart.signature));
    sqlite3_stmt* deleteRow=nullptr;
    QCOMPARE(sqlite3_prepare_v2(studio.catalog_,"DELETE FROM smart_analysis WHERE track_id=?;",-1,&deleteRow,nullptr),SQLITE_OK);
    sqlite3_bind_text(deleteRow,1,studio.deckMeta_[0].smart.trackId.c_str(),-1,SQLITE_TRANSIENT);
    QCOMPARE(sqlite3_step(deleteRow),SQLITE_DONE);
    QCOMPARE(sqlite3_changes(studio.catalog_),1);
    sqlite3_finalize(deleteRow);
    // Wait for the actual pressure protection to admit the job after the
    // controlled pause; a previous Sync cooldown is legitimate, not a failure.
    studio.setConcertMode(false);
    logTempoState(QStringLiteral("waiting for pressure cooldown"));
    QTRY_COMPARE_WITH_TIMEOUT(studio.deckTransportState(0).value("bpmState").toString(),QString("pending"),15000);
    logTempoState(QStringLiteral("first refinement admitted"));
    // Repeated safety pauses reject work but leave the track queued, never
    // mark it unknown or enqueue duplicate refinements. A later foreground
    // idle interval runs the same load/refinement entry point to completion.
    studio.setConcertMode(true);
    releaseCache.release();
    QTRY_COMPARE_WITH_TIMEOUT(studio.deckTransportState(0).value("bpmState").toString(),QString("queued"),10000);
    QCOMPARE(studio.deckMeta_[0].tempoRefinementCursor,0U);
    logTempoState(QStringLiteral("first interrupted refinement"));
    auto retryGate=std::make_shared<QSemaphore>();
    auto retryEntered=std::make_shared<QSemaphore>();
    studio.indexer_.start([retryGate,retryEntered]{retryEntered->release();retryGate->acquire();},2);
    Unblock releaseRetry{retryGate};
    QTRY_VERIFY_WITH_TIMEOUT(retryEntered->available()==1,15000);
    studio.setConcertMode(false);
    QTRY_COMPARE_WITH_TIMEOUT(studio.deckTransportState(0).value("bpmState").toString(),QString("pending"),15000);
    logTempoState(QStringLiteral("second refinement admitted"));
    studio.setConcertMode(true);
    releaseRetry.release();
    QTRY_COMPARE_WITH_TIMEOUT(studio.deckTransportState(0).value("bpmState").toString(),QString("queued"),10000);
    QCOMPARE(studio.deckMeta_[0].tempoRefinementCursor,0U);
    logTempoState(QStringLiteral("second interrupted refinement"));
    studio.setConcertMode(false);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("bpmKnown").toBool(),20000);
    logTempoState(QStringLiteral("measured tempo applied"));
    QVERIFY(std::abs(studio.state(0).value("bpm").toDouble()-128.)<1.);
    QVERIFY(!studio.state(0).value("gridConfirmed").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(bpmA->property("text").toString().endsWith(" BPM"),2000);
    // Both BPMs are now available to the separate Sync command tests.
    QVERIFY(studio.state(1).value("bpmKnown").toBool());
  }

  void testMusicDiscoveryRescanCancelAndDirectLoad() {
    ScanRootSettingsIsolation scanRoots;
    QTemporaryDir selected,outside;
    QVERIFY(selected.isValid() && outside.isValid());
    QVERIFY(QDir(selected.path()).mkpath("nested"));
    const QString a=selected.filePath("Alpha.wav"), b=selected.filePath("nested/Beta.WAV");
    const QString extra=outside.filePath("NotSelected.wav");
    const auto fixture=[](const QString& path,int seconds,int hz) {
      return QProcess::execute("ffmpeg",{"-nostdin","-v","error","-y","-f","lavfi","-i",
          QString("sine=frequency=%1:duration=%2:sample_rate=48000").arg(hz).arg(seconds),
          "-f","wav",path})==0;
    };
    QVERIFY(fixture(a,2,220)); QVERIFY(fixture(b,3,330)); QVERIFY(fixture(extra,2,440));
    QFile unrelated(selected.filePath("notes.txt"));
    QVERIFY(unrelated.open(QIODevice::WriteOnly)); unrelated.write("not audio"); unrelated.close();
    auto studio=std::make_unique<djfila::StudioBackend>();
    studio->settings_.remove("library/discoveryRoots");
    auto find=[&](const QString& path) {
      for (const auto& item:studio->libraryEntries()) {
        auto row=item.toMap();
        if (row.value("path").toString()==QFileInfo(path).canonicalFilePath() ||
            row.value("path").toString()==path) return row;
      }
      return QVariantMap{};
    };
    studio->scanFolder(QUrl::fromLocalFile(selected.path()));
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),15000);
    QCOMPARE(studio->libraryEntries().size(),2);
    QVERIFY(find(extra).isEmpty());
    QVERIFY(!find(a).contains("bpm")); // Metadata scan never invents BPM.
    QVERIFY(studio->libraryHasRoots());
    studio->toggleFavorite(QFileInfo(a).canonicalFilePath());
    studio->updateTrack(QFileInfo(a).canonicalFilePath(),"playlist","Fixture playlist");
    studio->updateTrack(QFileInfo(a).canonicalFilePath(),"rating",4);
    const QString oldSignature=find(a).value("indexSignature").toString();
    QVERIFY(fixture(a,4,220));
    studio->rescanMusic();
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),15000);
    QCOMPARE(studio->libraryEntries().size(),2);
    QVERIFY(find(a).value("indexSignature").toString()!=oldSignature);
    QVERIFY(find(a).value("favorite").toBool());
    QCOMPARE(find(a).value("rating").toInt(),4);
    QCOMPARE(find(a).value("playlist").toString(),QString("Fixture playlist"));
    studio->scanFolder(QUrl::fromLocalFile(outside.path()));
    studio->cancelLibraryScan();
    QTest::qWait(200);
    QVERIFY(!studio->libraryScanning());
    QVERIFY(find(extra).isEmpty());
    // Cancelled scope is remembered (it was explicitly chosen), but does not
    // appear until the next complete scan.
    studio->settings_.setValue("library/discoveryRoots",QStringList{selected.path()});
    QSignalSpy loaded(studio.get(),&djfila::StudioBackend::loaded);
    QVERIFY(studio->openTrack(0,find(a).value("path").toString()));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,15000);
    QVERIFY(studio->openTrack(1,find(b).value("path").toString()));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,15000);
    QCOMPARE(studio->state(0).value("count").toLongLong(),192000LL);
    QCOMPARE(studio->state(1).value("count").toLongLong(),144000LL);
    // Closing the deck/source before deleting avoids Windows open-file locks.
    const QString bCanonical=QFileInfo(b).canonicalFilePath();
    studio.reset();
    QVERIFY(QFile::remove(b));
    studio=std::make_unique<djfila::StudioBackend>();
    studio->rescanMusic();
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),15000);
    QCOMPARE(studio->libraryEntries().size(),2);
    QVERIFY(!find(bCanonical).isEmpty());
    QVERIFY(!find(bCanonical).value("exists").toBool());
    QVERIFY(find(a).value("favorite").toBool());
    studio->settings_.remove("library/discoveryRoots");
  }

  void testLargeLibraryBatchHeartbeatAndUnchangedRescan() {
    ScanRootSettingsIsolation scanRoots;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fixture=dir.filePath("tone-000.wav");
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-y","-f","lavfi","-i",
      "sine=frequency=220:duration=0.2:sample_rate=48000","-f","wav",fixture}),0);
    constexpr int count=240;
    for (int i=1;i<count;++i)
      QVERIFY(QFile::copy(fixture,dir.filePath(QString("tone-%1.wav").arg(i,3,10,QChar('0')))));
    auto studio=std::make_unique<djfila::StudioBackend>();
    int ticks=0;
    QTimer heartbeat;
    heartbeat.setInterval(8);
    connect(&heartbeat,&QTimer::timeout,this,[&ticks] { ++ticks; });
    heartbeat.start();
    QSignalSpy changes(studio.get(),&djfila::StudioBackend::catalogChanged);
    studio->scanFolder(QUrl::fromLocalFile(dir.path()));
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),60000);
    QCOMPARE(studio->libraryEntries().size(),count);
    QVERIFY(ticks>0);
    qInfo()<<"Library scan heartbeat ticks"<<ticks;
    QVERIFY(changes.count()>=10);
    const QString canonical=QFileInfo(fixture).canonicalFilePath();
    studio->toggleFavorite(canonical);
    studio->updateTrack(canonical,"rating",5);
    studio->updateTrack(canonical,"playlist","Large library fixture");
    const auto before=studio->libraryEntries();
    changes.clear();
    studio->rescanMusic();
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),60000);
    QCOMPARE(studio->libraryEntries(),before);
    QCOMPARE(changes.count(),0);
    // Cancellation immediately after restarting cannot delete any old row or
    // commit a stale generation; the following complete rescan still works.
    studio->rescanMusic();
    studio->cancelLibraryScan();
    studio->rescanMusic();
    QTRY_VERIFY_WITH_TIMEOUT(!studio->libraryScanning(),60000);
    QCOMPARE(studio->libraryEntries(),before);
    heartbeat.stop();
  }

  void testDiscoveredUriMetadataMergePreservesUserData() {
    auto studio=std::make_unique<djfila::StudioBackend>();
    const QString uri="content://media/external_primary/audio/media/42";
    const unsigned token=++studio->libraryScanGeneration_;
    studio->libraryScanning_=true;
    QVariantMap source{{"path",uri},{"sourceUri",uri},{"sourceIdentity",uri},
      {"sourceKind","mediastore"},{"name","Discovered fixture"},{"exists",true},
      {"status","Unanalyzed"},{"indexSignature","media-1"}};
    studio->applyLibraryScanBatch(token,{source});
    QCOMPARE(studio->libraryEntries().size(),1);
    studio->toggleFavorite(uri);
    studio->updateTrack(uri,"playlist","Keep this playlist");
    studio->updateTrack(uri,"rating",5);
    source["indexSignature"]="media-2";
    source["name"]="Updated fixture";
    studio->applyLibraryScanBatch(token,{source});
    QCOMPARE(studio->libraryEntries().size(),1);
    const auto row=studio->libraryEntries().first().toMap();
    QCOMPARE(row.value("name").toString(),QString("Updated fixture"));
    QVERIFY(row.value("favorite").toBool());
    QCOMPARE(row.value("playlist").toString(),QString("Keep this playlist"));
    QCOMPARE(row.value("rating").toInt(),5);
    QVERIFY(!row.contains("bpm"));
    studio->finishLibraryScan(token,{},true,{},QString("Permission denied; scan incomplete."));
    QCOMPARE(studio->libraryEntries().size(),1);
    QVERIFY(studio->libraryEntries().first().toMap().value("exists").toBool());
  }

  void testLocalMediaAndCatalog() {
    ScanRootSettingsIsolation scanRoots;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto file=dir.filePath(QStringLiteral("\u00e9l\u00e8ve.flac"));
    QCOMPARE(QProcess::execute("ffmpeg",{"-nostdin","-v","error","-f","lavfi","-i",
      "sine=frequency=445:duration=3:sample_rate=44100","-metadata","title=Offline","-metadata","artist=Local Artist","-metadata","genre=Fixture",file}),0);
    {
      auto studioStorage = std::make_unique<djfila::StudioBackend>();
      auto& studio = *studioStorage;
      QSignalSpy scan(&studio,&djfila::StudioBackend::catalogChanged);
      studio.scanFolder(QUrl::fromLocalFile(dir.path()));
      QTRY_COMPARE_WITH_TIMEOUT(scan.count(),1,5000);
      QCOMPARE(studio.libraryEntries().first().toMap()["artist"].toString(),QString("Local Artist"));
      QCOMPARE(studio.libraryEntries().first().toMap()["genre"].toString(),QString("Fixture"));
      QSignalSpy loaded(&studio,&djfila::StudioBackend::loaded);
      QVERIFY(studio.openTrack(0,file));
      QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,15000);
      QCOMPARE(studio.libraryEntries().size(),1);
      auto state=studio.state(0);
      QCOMPARE(state["name"].toString(),QString("Offline"));
      QCOMPARE(state["count"].toLongLong(),144000LL);
      QVERIFY(!state["wave"].toString().isEmpty());
      QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0)["smallWave"].toString().isEmpty(),15000);
      studio.setSmartMode(0);
      QVERIFY(studio.correctGrid(0,126,12));
      studio.perform({{"op","seek"},{"id",0},{"value",0.5}});
      studio.perform({{"op","pad"},{"id",0},{"k",0}});
      studio.toggleFavorite(file);
      studio.action(0,1);
      QVERIFY(!studio.correctGrid(0,130,0));
      float l[256]{},r[256]{};
      djfila::EngineOutputs out;
      out.masterL=l; out.masterR=r;
      studio.audioEngine().process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
      QCOMPARE(studio.state(0)["frame"].toLongLong(),72256LL);
      QVERIFY(std::any_of(l,l+256,[](float x){return std::abs(x)>0.001f;}));
    }
    auto restoredStorage = std::make_unique<djfila::StudioBackend>();
    auto& restored = *restoredStorage;
    QCOMPARE(restored.libraryEntries().size(),1);
    auto row=restored.libraryEntries().first().toMap();
    QVERIFY(row["favorite"].toBool());
    QCOMPARE(row["cues"].toList().first().toDouble(),72000.);
    QCOMPARE(row["bpm"].toDouble(),126.);
    auto moved=dir.filePath("moved.flac");
    QVERIFY(QFile::rename(file,moved));
    QVERIFY(!restored.openTrack(0,file));
    QVERIFY(!restored.libraryEntries().first().toMap()["exists"].toBool());
    QVERIFY(restored.relinkTrack(file,QUrl::fromLocalFile(moved)));
    auto reopenedStorage = std::make_unique<djfila::StudioBackend>();
    auto& reopened = *reopenedStorage;
    auto events=reopened.performanceHistory();
    QVERIFY(!events.isEmpty());
    QCOMPARE(events.first().toMap()["path"].toString(),moved);
    QVERIFY(reopened.saveSmartPlaylist("Rated favorites",{{"favorite",true},{"sort",2},{"bpm",120}}));
    QVERIFY(!reopened.saveSmartPlaylist("Rated favorites",{}));
    auto rule=reopened.smartPlaylists().first().toMap()["filters"].toMap();
    QCOMPARE(rule["bpm"].toInt(),120);
    QVERIFY(rule["favorite"].toBool());
    auto linked=reopened.libraryEntries().first().toMap();
    QCOMPARE(linked["path"].toString(),moved);
    QVERIFY(linked["favorite"].toBool());
    QCOMPARE(linked["cues"].toList().first().toDouble(),72000.);
    QCOMPARE(linked["bpm"].toDouble(),126.);
  }

  void testNativeQmlLoadsZeroErrorsAndModeSwitchPreservesPlayback() {
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    QVERIFY(studio.loadDemoTracks());

    // Start playback on Deck A through authoritative C++ engine
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.state(0).value("playing").toBool());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));

    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });

    // 1. Load full AppRoot.qml (hosts untouched Live.qml + ConcertMode + StageView + Soundcheck + SmartPanel + Diagnostics)
    const QUrl appRootUrl = QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml")));
    engine.load(appRootUrl);
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load");

    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    auto* touch=QTest::createTouchDevice();
    QTest::qWait(1100); // let the nonblocking startup splash finish
#ifdef Q_OS_WIN
    QCOMPARE(window->property("desktopLibraryOpen").toBool(),true);
#else
    QCOMPARE(window->property("desktopLibraryOpen").toBool(),false);
#endif
    // The restored Live page retains its original geometry; its Studio button
    // must actually open the navigation menu rather than reload Live.
    auto* studioButton = window->findChild<QQuickItem*>(QStringLiteral("phantomStudioButton"));
    QVERIFY(studioButton);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        studioButton->mapToScene(studioButton->boundingRect().center()).toPoint());
    auto* studioMenu = window->findChild<QObject*>(QStringLiteral("phantomStudioMenu"));
    QVERIFY(studioMenu);
    QTRY_VERIFY_WITH_TIMEOUT(studioMenu->property("opened").toBool(), 1500);
    QVERIFY(QMetaObject::invokeMethod(studioMenu, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!studioMenu->property("opened").toBool(), 1500);
    // Original platter holds at zero velocity after a move when the pointer
    // stops, then releases exactly once. Keepalive samples never release it.
    // Repeater delegates are visual children but need not be QObject children.
    auto findVisual = [](auto&& self, QQuickItem* item, const QString& name) -> QQuickItem* {
      if (!item) return nullptr;
      if (item->objectName()==name) return item;
      for (auto* child : item->childItems()) if (auto* found=self(self,child,name)) return found;
      return nullptr;
    };
    auto* wheel = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPlatter0"));
    QVERIFY(wheel);
    QSignalSpy gestures(wheel, SIGNAL(gesture(double,double,bool)));
    QVERIFY(gestures.isValid());
    const auto center = wheel->mapToScene(wheel->boundingRect().center()).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier,center);
    QTRY_VERIFY_WITH_TIMEOUT(studio.audioEngine().deck(0).scratching, 500);
    QTest::mouseMove(window,center + QPoint(12,0));
    QTest::qWait(120);
    QVERIFY(studio.audioEngine().deck(0).scratching);
    QVERIFY(std::abs(studio.audioEngine().deck(0).scratchVelocity) < 1e-4f);
    bool observedMove = false;
    for(const auto& sample : gestures) {
      QVERIFY(sample.at(2).toBool());
      if(std::abs(sample.at(1).toDouble()) > 1e-4) observedMove = true;
    }
    QVERIFY(observedMove);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,center + QPoint(12,0));
    QTRY_VERIFY_WITH_TIMEOUT(!studio.audioEngine().deck(0).scratching, 500);
    const int stoppedCount = gestures.count();
    QTest::qWait(100);
    QCOMPARE(gestures.count(), stoppedCount); // timer stopped, no duplicate release
    int releases = 0;
    for(const auto& sample : gestures) if(!sample.at(2).toBool()) ++releases;
    QCOMPARE(releases,1);
    // Model real Android residual insets, with a portrait status/navigation band
    // and a landscape cutout/navigation band. This exercises the same original
    // Live layout and toolbar entry point without requiring a physical Android
    // activity; the native Java calculation still needs on-device verification.
    for (const auto& viewport : {QSize(390,844), QSize(844,390)}) {
      const bool portrait = viewport.height() > viewport.width();
      const int l = portrait ? 0 : 36, t = portrait ? 42 : 24;
      const int r = portrait ? 0 : 12, b = 28;
      window->resize(viewport);
      window->setProperty("platformInsets", QVariantMap{{"top",t},{"bottom",b},{"left",l},{"right",r}});
      window->setProperty("activeWorkspace",0);
      QTest::qWait(80);
      auto* content = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomSafeContent"));
      auto* crossfader = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomCrossfader"));
      QVERIFY(content && crossfader);
      const QRectF safeRect(l,t,viewport.width()-l-r,viewport.height()-t-b);
      QVERIFY(safeRect.adjusted(-1,-1,1,1).contains(content->mapRectToScene(content->boundingRect())));
      QVERIFY(safeRect.adjusted(-1,-1,1,1).contains(crossfader->mapRectToScene(crossfader->boundingRect())));

      QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
          studioButton->mapToScene(studioButton->boundingRect().center()).toPoint());
      QTRY_VERIFY_WITH_TIMEOUT(studioMenu->property("opened").toBool(), 1500);
      QRectF menuRect(studioMenu->property("x").toReal(), studioMenu->property("y").toReal(),
                      studioMenu->property("width").toReal(), studioMenu->property("height").toReal());
      QVERIFY(safeRect.adjusted(-1,-1,1,1).contains(menuRect));
      auto* menuEntry = studioMenu->findChild<QQuickItem*>(QStringLiteral("phantomStudioLibraryEntry"));
      QVERIFY(menuEntry);
      const auto color = QQmlProperty::read(menuEntry, "contentItem.color").value<QColor>();
      QVERIFY(color.isValid());
      QVERIFY(qGray(color.rgb()) > 120);
      QVERIFY(QMetaObject::invokeMethod(studioMenu, "close"));
      QTRY_VERIFY_WITH_TIMEOUT(!studioMenu->property("opened").toBool(), 1500);

      window->setProperty("activeWorkspace",5);
      QTest::qWait(80);
      auto* header = window->findChild<QQuickItem*>(QStringLiteral("phantomWorkspaceHeader"));
      auto* chooser = window->findChild<QQuickItem*>(QStringLiteral("phantomWorkspaceChooser"));
      QVERIFY(header && chooser);
      QVERIFY(safeRect.adjusted(-1,-1,1,1).contains(chooser->mapRectToScene(chooser->boundingRect())));
      QVERIFY(safeRect.adjusted(-1,-1,1,1).contains(content->mapRectToScene(content->boundingRect())));
      QCOMPARE(QQmlProperty::read(chooser, "palette.windowText").value<QColor>(), QColor("#F1F3F7"));
      QCOMPARE(QQmlProperty::read(chooser, "palette.toolTipText").value<QColor>(), QColor("#F1F3F7"));
      // Playback is untouched while switching and reserving insets.
      QVERIFY(studio.state(0).value("playing").toBool());
    }
    window->setProperty("platformInsets", QVariantMap{{"top",0},{"bottom",0},{"left",0},{"right",0}});
    // Diagnostics exposes full audio routing and emergency controls on both sizes.
    window->setProperty("activeWorkspace",5);
    for (QSize size:{QSize(390,844),QSize(844,390)}) {
      window->resize(size);
      QTest::qWait(150);
      QQuickItem* button=nullptr;
      for (auto* item:window->findChildren<QQuickItem*>()) {
        if (item->property("text").toString()=="MIC MUTE" && item->isVisible() && item->isEnabled()) {
          button=item;
          break;
        }
      }
      QVERIFY(button);
      auto point=button->mapToScene(button->boundingRect().center()).toPoint();
      QVERIFY(QRect(QPoint{},window->size()).contains(point));
      QTest::touchEvent(window,touch).press(0,point,window);
      QTest::touchEvent(window,touch).release(0,point,window);
      QTRY_VERIFY_WITH_TIMEOUT(studio.emergencyMicMute(),1500);
      studio.setEmergencyMicMute(false);
    }
    window->setProperty("activeWorkspace",6);
    QTest::qWait(120);
    QCOMPARE(window->property("activeWorkspace").toInt(),6);
    window->setProperty("activeWorkspace",7);
    QTest::qWait(120);
    QCOMPARE(window->property("activeWorkspace").toInt(),7);
    window->setProperty("activeWorkspace",8); // full-window Prepare library
    QTest::qWait(120);
    QCOMPARE(window->property("activeWorkspace").toInt(),8);
    QVERIFY(studio.state(0).value("playing").toBool());
    window->setProperty("activeWorkspace",0);
    // Original library action must work on a wide but short window too.
    auto* drawer=window->findChild<QObject*>(QStringLiteral("phantomLibraryDrawer"));
    auto* dock=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomDesktopLibraryDock"));
    QVERIFY(drawer && dock);
    window->resize(844,390);
    window->setProperty("desktopLibraryOpen",false);
    QTest::qWait(100);
    QVERIFY(QMetaObject::invokeMethod(window,"toggleMusicLibrary"));
    QTRY_VERIFY_WITH_TIMEOUT(drawer->property("opened").toBool(),1500);
    QVERIFY(!dock->isVisible());
    QVERIFY(QMetaObject::invokeMethod(drawer,"close"));
    QTRY_VERIFY_WITH_TIMEOUT(!drawer->property("opened").toBool(),1500);
    window->resize(1200,780);
    QTest::qWait(100);
    QVERIFY(QMetaObject::invokeMethod(window,"toggleMusicLibrary"));
    qInfo() << "Dock requested" << window->size() << window->property("desktopLibraryOpen")
            << window->property("canDockLibrary") << dock->isVisible() << dock->width() << dock->height();
    (void)window->grabWindow();
    QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && dock->height()>=100,1500);
    QTest::qWait(80);
    (void)window->grabWindow();
    qInfo() << "Dock settled" << dock->width() << dock->height() << dock->mapToScene(QPointF())
            << dock->parentItem()->height();
    QVERIFY(studio.state(0).value("playing").toBool());

    // Equal playhead movement must invalidate the phase seam, not XOR to zero.
    auto* seam=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomPhaseSeam"));
    auto* scope=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomWaveA"));
    auto* live=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomOriginalLive"));
    QVERIFY(seam && scope && live);
    auto* scopeB=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomWaveB"));
    auto* overviewA=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomOverview0"));
    auto* overviewB=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomOverview1"));
    auto* marker=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomWavePlayhead"));
    QVERIFY(scopeB && overviewA && overviewB && marker);
    // At desktop size both decks share the same time axis, one fixed playhead
    // and an eight-pixel comparison seam. Per-deck overviews remain horizontal.
    qInfo() << "Docked wave geometry" << live->width() << live->height()
            << scope->width() << scope->height() << seam->width() << seam->height()
            << marker->width() << marker->height() << live->property("verticalWaveforms");
    QTRY_VERIFY_WITH_TIMEOUT(live->property("verticalWaveforms").toBool(),1000);
    QVERIFY(scope->property("vertical").toBool() && scopeB->property("vertical").toBool());
    QVERIFY(!overviewA->property("vertical").toBool() && !overviewB->property("vertical").toBool());
    QCOMPARE(scope->height(),scopeB->height());
    QCOMPARE(scope->height(),seam->height());
    QCOMPARE(seam->width(),qreal(8));
    QCOMPARE(marker->height(),qreal(2));
    QVERIFY(std::abs(marker->y()+1-scope->height()/2)<.01);
    QVERIFY(std::abs(scope->x()+scope->width()+seam->width()-scopeB->x())<.01);
    QVERIFY(!scope->property("waveSamples").toString().isEmpty());
    QVERIFY(!scopeB->property("waveSamples").toString().isEmpty());
    // The open, docked library must coexist with the vertical lanes.
    QVERIFY(dock->isVisible() && dock->height()>=100);
    QVERIFY(scope->height()>=180);
#ifdef Q_OS_WIN
    QVERIFY(live->property("compactDesktopWaves").toBool());
    QVERIFY(live->property("waveW").toInt()<=qRound(live->width()*0.24));
    QVERIFY(scope->height()<=320);
    QVERIFY(dock->height()>=live->height()*0.50);
    const auto laneBounds=scope->mapRectToScene(scope->boundingRect()).united(scopeB->mapRectToScene(scopeB->boundingRect()));
    const auto liveBounds=live->mapRectToScene(live->boundingRect());
    QVERIFY(std::abs(laneBounds.center().x()-liveBounds.center().x())<=1.0);
    auto* wheelB=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomPlatter1"));
    QVERIFY(wheelB);
    QVERIFY(!laneBounds.intersects(wheel->mapRectToScene(wheel->boundingRect())));
    QVERIFY(!laneBounds.intersects(wheelB->mapRectToScene(wheelB->boundingRect())));
    QVERIFY(live->property("desktopWorkstation").toBool());
    // Calm beat-scaled workstation motion is independent of instantaneous
    // playback rate; the real transport frames determine movement.
    QVariant spanResult;
    auto viewSpan=[&](double bpm,double speed,bool beatScale) {
      const QVariantMap transport{{"rate",48000.},{"bpm",bpm},{"speed",speed}};
      return QMetaObject::invokeMethod(live,"waveSourceSpan",Q_RETURN_ARG(QVariant,spanResult),
        Q_ARG(QVariant,QVariant(transport)),Q_ARG(QVariant,QVariant(beatScale)));
    };
    QVERIFY(viewSpan(100.,1.2,true)); const double span100=spanResult.toDouble();
    QVERIFY(viewSpan(120.,1.,true)); const double span120=spanResult.toDouble();
    // The same effective BPM must move the two beat-scaled lanes equally fast.
    QVERIFY(std::abs(1.2/span100 - 1./span120)<1.e-10);
    QVERIFY(viewSpan(100.,.8,true)); QCOMPARE(spanResult.toDouble(),span100);
    QVERIFY(viewSpan(0.,1.4,true)); QCOMPARE(spanResult.toDouble(),16.*48000./live->property("zoom").toDouble());
    QVERIFY(viewSpan(100.,1.2,false)); QCOMPARE(spanResult.toDouble(),10.*48000.*1.2/live->property("zoom").toDouble());
    const double bpmA = studio.deckTransportState(0).value("bpm").toDouble();
    QVERIFY(bpmA > 0);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(scope->property("sourceSpan").toDouble() - 32.0*48000.0*60.0/bpmA/live->property("zoom").toDouble()) < 1.0, 1000);
    QCOMPARE(overviewA->property("sourceSpan").toDouble(), studio.deckTransportState(0).value("count").toDouble());
    auto* nav=findVisual(findVisual,live,QStringLiteral("phantomDesktopNav"));
    auto* list=findVisual(findVisual,dock,QStringLiteral("phantomPrepareTracks"));
    auto* columns=findVisual(findVisual,dock,QStringLiteral("phantomDesktopLibraryColumns"));
    auto* sidebar=findVisual(findVisual,dock,QStringLiteral("phantomDesktopLibrarySidebar"));
    QVERIFY(nav && nav->isVisible() && list && list->isVisible() && columns && columns->isVisible() && sidebar && sidebar->isVisible());
    auto verifyDesktopDecks=[&]{
      for(int i=0;i<2;++i) {
        auto item=[&](const QString& id){return findVisual(findVisual,live,id+QString::number(i));};
        auto* deck=item("phantomDesktopDeckPanel"); auto* pads=item("phantomDesktopPadGrid");
        auto* tempo=item("phantomDesktopTempoRegion"); auto* platter=item("phantomPlatter");
        auto* transport=item("phantomTransportCue");
        if(!deck || !pads || !tempo || !platter || !transport || !deck->isVisible() ||
           !pads->isVisible() || !tempo->isVisible() || !transport->isVisible()) return false;
        const auto bounds=[](QQuickItem* x){return x->mapRectToScene(x->boundingRect());};
        const auto card=bounds(deck).adjusted(-1,-1,1,1);
        if(!card.contains(bounds(pads)) || !card.contains(bounds(tempo)) ||
           !card.contains(bounds(platter)) || !card.contains(bounds(transport)) ||
           bounds(platter).intersects(bounds(pads)) || bounds(platter).intersects(bounds(tempo)) ||
           bounds(platter).intersects(bounds(transport))) return false;
      }
      return true;
    };
    QVERIFY(verifyDesktopDecks());
    QVERIFY2(list->height()>=26*6,"Desktop library must expose at least six rows at 1200x780");
    // Use real pointer input on the newly exposed existing tempo control,
    // then restore the original authoritative rate for later playback tests.
    auto* tempoSlider=findVisual(findVisual,live,QStringLiteral("phantomDesktopTempo0"));QVERIFY(tempoSlider);
    QTRY_VERIFY_WITH_TIMEOUT(tempoSlider->isVisible() && tempoSlider->isEnabled(),1000);
    QSignalSpy tempoMoved(tempoSlider,SIGNAL(moved()));QVERIFY(tempoMoved.isValid());
    const double beforeTempo=studio.state(0).value("baseSpeed").toDouble();
    const double beforeWaveSpan=scope->property("sourceSpan").toDouble();
    const auto p0=tempoSlider->mapToScene(QPointF(tempoSlider->width()/2,tempoSlider->height()*.48)).toPoint();
    const auto p1=tempoSlider->mapToScene(QPointF(tempoSlider->width()/2,tempoSlider->height()*.77)).toPoint();
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,p0);
    QTest::mouseMove(window,p1,40);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,p1);
    QVERIFY2(tempoMoved.count()>0,"Desktop tempo hit surface did not receive pointer input");
    const double requestedRate=tempoSlider->property("localValue").toDouble();
    QVERIFY2(std::abs(requestedRate-beforeTempo)>.02,"Pointer drag did not change requested rate");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("baseSpeed").toDouble()-requestedRate)<.002,1500);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(tempoSlider->property("shown").toDouble()-requestedRate)<.002,1500);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(scope->property("sourceSpan").toDouble()-beforeWaveSpan)<1.0,1000);
    studio.perform({{"id",0},{"op","tempo"},{"value",beforeTempo}});
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("baseSpeed").toDouble()-beforeTempo)<.002,1500);
#endif
    QVERIFY(scope->mapToScene(QPointF(0,scope->height())).y()<=dock->mapToScene(QPointF()).y()+.5);
    QVERIFY(scopeB->mapToScene(QPointF(0,scopeB->height())).y()<=dock->mapToScene(QPointF()).y()+.5);
#ifdef Q_OS_WIN
    for (const QSize desktop : {QSize(1600,900), QSize(1366,768), QSize(1093,614), QSize(1024,600), QSize(911,512), QSize(911,480)}) {
      window->resize(desktop);
      QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && dock->height()>=140,1500);
      QTest::qWait(80);
      auto* cross=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomCrossfader"));
      QVERIFY(cross && cross->isVisible());
      QVERIFY(live->mapRectToScene(live->boundingRect()).adjusted(-1,-1,1,1).contains(cross->mapRectToScene(cross->boundingRect())));
      QVERIFY(studio.state(0).value("playing").toBool());
      QTRY_VERIFY_WITH_TIMEOUT(live->property("desktopWorkstation").toBool() && verifyDesktopDecks(),1500);
      QTRY_VERIFY_WITH_TIMEOUT(list->height()>=26*(desktop.height()>=768?6:(desktop.height()>=600?4:3)),1500);
      if(desktop.height()>=470) {
        QTRY_VERIFY_WITH_TIMEOUT(live->property("verticalWaveforms").toBool(),1500);
        QVERIFY(live->property("waveW").toInt()<=360);
        QVERIFY(scope->height()<=320);
      }
      // The 911x480 logical client area represents a 1366x768 laptop
      // at 150% scaling after subtracting window chrome. Exercise both
      // deck faders, searchable large catalog, and mixer/dock transitions.
      if (desktop==QSize(911,480)) {
        for(int deck=0;deck<2;++deck) {
          auto* slider=findVisual(findVisual,live,QString("phantomDesktopTempo%1").arg(deck));
          QVERIFY(slider && slider->isVisible() && slider->isEnabled());
          const double prior=studio.state(deck).value("baseSpeed").toDouble();
          QSignalSpy moved(slider,SIGNAL(moved()));
          QVERIFY(moved.isValid());
          const auto top=slider->mapToScene(QPointF(slider->width()/2,slider->height()*.23)).toPoint();
          const auto bottom=slider->mapToScene(QPointF(slider->width()/2,slider->height()*.78)).toPoint();
          QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,top);
          QTest::mouseMove(window,bottom,40);
          QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,bottom);
          QVERIFY(moved.count()>0);
          const double target=slider->property("localValue").toDouble();
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(deck).value("baseSpeed").toDouble()-target)<.002,1500);
          studio.perform({{"id",deck},{"op","tempo"},{"value",prior}});
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(deck).value("baseSpeed").toDouble()-prior)<.002,1500);
        }
        auto saved=studio.library_;
        studio.library_.clear();
        for(int row=0;row<2088;++row)studio.library_.append(QVariantMap{
          {"path",QString("synthetic-catalog-%1.wav").arg(row)},
          {"name",QString("Catalog test %1").arg(row,4,10,QLatin1Char('0'))},
          {"artist",QString("Synthetic fixture")},{"duration",180.0},{"exists",true}});
        emit studio.catalogChanged();
        QTRY_COMPARE_WITH_TIMEOUT(list->property("count").toInt(),2088,2500);
        auto* search=findVisual(findVisual,dock,QStringLiteral("phantomPrepareSearch"));
        QVERIFY(search && search->isVisible() && search->width()>=100);
        search->setProperty("text",QStringLiteral("Catalog test 2087"));
        QTRY_COMPARE_WITH_TIMEOUT(list->property("count").toInt(),1,2500);
        search->setProperty("text",QString());
        QTRY_COMPARE_WITH_TIMEOUT(list->property("count").toInt(),2088,2500);
        studio.library_=std::move(saved);emit studio.catalogChanged();
        live->setProperty("hubOpen",true);
        QTRY_VERIFY_WITH_TIMEOUT(!dock->isVisible(),1500);
        QVERIFY(studio.state(0).value("playing").toBool());
        live->setProperty("hubOpen",false);
        QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && verifyDesktopDecks(),1500);
      }
      // Optional CI review images use synthetic catalog metadata only;
      // no private user files and no writes to the real catalog.
      const auto previewDir=qEnvironmentVariable("PHANTOM_DESKTOP_PREVIEW_DIR");
      if(!previewDir.isEmpty() && (desktop==QSize(1366,768) || desktop==QSize(1024,600) || desktop==QSize(1093,614) || desktop==QSize(911,480))) {
        auto saved=studio.library_;
        studio.library_.clear();
        for(int row=0;row<14;++row)studio.library_.append(QVariantMap{
            {"path",QString("synthetic-preview-%1.wav").arg(row)},{"name",QString("Studio test track %1").arg(row+1,2,10,QLatin1Char('0'))},
            {"artist",QString("Synthetic fixture %1").arg(row%4+1)},{"duration",180.+row*6},
            {"bpm",98.+row*2},{"key",QString("8A")},{"playlist",QString("Test crate")},{"exists",true}});
        emit studio.catalogChanged();
        QTest::qWait(180);
        const auto snapshot=window->grabWindow();
        studio.library_=std::move(saved);emit studio.catalogChanged();
        QVERIFY2(!snapshot.isNull(),"Offscreen desktop review image unavailable");
        QVERIFY(QDir().mkpath(previewDir));
        QVERIFY(snapshot.save(QDir(previewDir).filePath(QString("PHANTOM-desktop-preview-%1x%2.png").arg(desktop.width()).arg(desktop.height()))));
      }
    }
    window->resize(1200,780);
#endif
    window->setProperty("desktopLibraryOpen",false);
    QTRY_VERIFY_WITH_TIMEOUT(!dock->isVisible(),1000);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("verticalWaveforms").toBool(),1000);
    for (const QSize compact : {QSize(844,390),QSize(390,844)}) {
      window->resize(compact);
      QTRY_VERIFY_WITH_TIMEOUT(!live->property("verticalWaveforms").toBool(),1000);
      QVERIFY(!scope->property("vertical").toBool() && !scopeB->property("vertical").toBool());
      QCOMPARE(scope->width(),scopeB->width());
      QCOMPARE(seam->height(),qreal(8));
      QCOMPARE(marker->width(),qreal(2));
    }
    window->resize(1200,780);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("verticalWaveforms").toBool(),1000);
    live->setProperty("touchMixer",true);
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("verticalWaveforms").toBool(),1000);
    QVERIFY(!live->property("compactDesktopWaves").toBool());
    QVERIFY(!live->property("desktopWorkstation").toBool());
    QCOMPARE(live->property("waveW").toInt(),live->property("rawWaveW").toInt());
    live->setProperty("touchMixer",false);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("verticalWaveforms").toBool(),1000);
    // Static spectral axis can exceed the actual transport length after EOF.
    // Exercise both real QML mappers, including an old peer with no axis.
    const auto actualMediaA=studio.deckMediaMeta(0);
    const auto actualMediaB=studio.deckMediaMeta(1);
    const double actualFrames=studio.deckTransportState(0).value("count").toDouble();
    QVERIFY(actualFrames>0);
    QVariantMap axisMedia=actualMediaA;
    axisMedia["waveFrameCount"]=actualFrames*2.;
    axisMedia["wave"]=QString(17,QLatin1Char('?'));
    axisMedia["smallWave"]=QStringLiteral("??");
    QVariant bin;
    auto binAt=[&](QQuickItem* item,double frame) {
      return QMetaObject::invokeMethod(item,"waveBinAtFrame",Q_RETURN_ARG(QVariant,bin),Q_ARG(QVariant,QVariant(frame)));
    };
    QVERIFY(live->setProperty("deckMedia",QVariantList{axisMedia,actualMediaB}));
    QTRY_COMPARE_WITH_TIMEOUT(scope->property("waveFrameCount").toDouble(),actualFrames*2.,1000);
    QVERIFY(binAt(scope,actualFrames/2.)); QCOMPARE(bin.toDouble(),4.25);
    QVERIFY(binAt(overviewA,actualFrames/2.)); QCOMPARE(bin.toDouble(),17./64.);
    const auto axisKey=scope->property("renderKey").toString();
    axisMedia.remove("waveFrameCount");
    QVERIFY(live->setProperty("deckMedia",QVariantList{axisMedia,actualMediaB}));
    QTRY_COMPARE_WITH_TIMEOUT(scope->property("waveFrameCount").toDouble(),actualFrames,1000);
    QVERIFY(binAt(scope,actualFrames/2.)); QCOMPARE(bin.toDouble(),8.5);
    QVERIFY(scope->property("renderKey").toString()!=axisKey);
    QVERIFY(live->setProperty("deckMedia",QVariantList{actualMediaA,actualMediaB}));
    axisMedia["waveFrameCount"]=actualFrames*2.;
    window->setProperty("activeWorkspace",6);
    auto* lane0=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomFourLane0"));
    auto* graph0=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomFourWave0"));
    auto* fourView=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomFourDeckView"));
    QVERIFY(lane0 && graph0 && fourView);
    QTRY_VERIFY_WITH_TIMEOUT(graph0->isVisible(),1000);
    QVERIFY(fourView->setProperty("zoom",1));
    QVERIFY(lane0->setProperty("media",axisMedia));
    QTRY_COMPARE_WITH_TIMEOUT(graph0->property("waveFrameCount").toDouble(),actualFrames*2.,1000);
    QVERIFY(binAt(graph0,actualFrames/2.)); QCOMPARE(bin.toDouble(),17./64.);
    QVERIFY(fourView->setProperty("zoom",2));
    QVERIFY(binAt(graph0,actualFrames/2.)); QCOMPARE(bin.toDouble(),4.25);
    axisMedia.remove("waveFrameCount");
    QVERIFY(lane0->setProperty("media",axisMedia));
    QTRY_COMPARE_WITH_TIMEOUT(graph0->property("waveFrameCount").toDouble(),actualFrames,1000);
    QVERIFY(binAt(graph0,actualFrames/2.)); QCOMPARE(bin.toDouble(),8.5);
    QVERIFY(lane0->setProperty("media",actualMediaA));
    QVERIFY(fourView->setProperty("zoom",1));
    window->setProperty("activeWorkspace",0);
    QTRY_VERIFY_WITH_TIMEOUT(scope->isVisible(),1000);
    QCOMPARE(studio.deckTransportState(0).value("count").toDouble(),actualFrames);
    // Actual vertical drag moves the authoritative playhead, not a cosmetic cursor.
    studio.audioEngine().deck(0).playhead=48000.;
    QTRY_COMPARE_WITH_TIMEOUT(scope->property("paintKey").toString().section('|',1,1),QStringLiteral("48000"),1500);
    (void)window->grabWindow();QTest::qWait(40);
    const QPoint dragStart=scope->mapToScene(scope->boundingRect().center()).toPoint();
    const auto dragTrack=studio.deckTransportState(0);
    const auto speed=dragTrack.value("speed").toDouble();
    const auto rate=dragTrack.value("rate").toDouble();
    // The seek must move by the same source-frame distance as the displayed
    // lane, independently calculated from the current workstation or legacy scale.
    const double zoom=std::max(1.,live->property("zoom").toDouble());
    const double bpm=dragTrack.value("bpm").toDouble();
    const bool beatScale=live->property("desktopWorkstation").toBool();
    const double span=(beatScale ? ((std::isfinite(bpm) && bpm>0. && bpm<=400.) ? 32.*rate*60./bpm : 16.*rate)
                                 : 10.*rate*std::max(.1,speed))/zoom;
    QVERIFY(std::abs(scope->property("sourceSpan").toDouble()-span)<1.);
    const double expected=std::clamp(48000.+20.*span/scope->height(),0.,dragTrack.value("count").toDouble());
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,dragStart);
    QTest::mouseMove(window,dragStart-QPoint(0,20),50);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,dragStart-QPoint(0,20));
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.deckTransportState(0).value("frame").toDouble()-expected)<128.,1000);
    QVERIFY(studio.state(0).value("playing").toBool());
    studio.audioEngine().deck(0).playhead=48000.;
    studio.audioEngine().deck(1).playhead=48000.;
    QCOMPARE(studio.state(0).value("frame").toLongLong(),48000LL);
    QCOMPARE(studio.state(1).value("frame").toLongLong(),48000LL);
    // Wait for exact frame fields on both decks, not the sample-rate field.
    QTRY_COMPARE_WITH_TIMEOUT(scope->property("paintKey").toString().section('|',1,1),QStringLiteral("48000"),1500);
    QTRY_COMPARE_WITH_TIMEOUT(seam->property("paintKey").toString().section('|',0,0),QStringLiteral("187"),1500);
    QTRY_COMPARE_WITH_TIMEOUT(seam->property("paintKey").toString().section('|',8,8),QStringLiteral("187"),1500);
    const auto seamBefore=seam->property("paintKey").toString();
    const auto scopeBefore=scope->property("paintKey").toString();
    QVERIFY(seamBefore.startsWith("187|"));
    QVERIFY(!scopeBefore.isEmpty());
    studio.audioEngine().deck(0).playhead+=1024.;
    studio.audioEngine().deck(1).playhead+=1024.;
    QCOMPARE(studio.state(0).value("frame").toLongLong(),49024LL);
    QCOMPARE(studio.state(1).value("frame").toLongLong(),49024LL);
    QTRY_COMPARE_WITH_TIMEOUT(scope->property("paintKey").toString().section('|',1,1),QStringLiteral("49024"),1500);
    QTRY_COMPARE_WITH_TIMEOUT(seam->property("paintKey").toString().section('|',0,0),QStringLiteral("191"),1500);
    QTRY_COMPARE_WITH_TIMEOUT(seam->property("paintKey").toString().section('|',8,8),QStringLiteral("191"),1500);
    QVERIFY(seam->property("paintKey").toString()!=seamBefore);
    QVERIFY(scope->property("paintKey").toString()!=scopeBefore);
    const auto scopeAfter=scope->property("paintKey").toString();
    QTest::qWait(120);
    QCOMPARE(scope->property("paintKey").toString(),scopeAfter);
    live->setProperty("zoom",2);
    QTRY_VERIFY_WITH_TIMEOUT(scope->property("paintKey").toString()!=scopeAfter,500);
    live->setProperty("zoom",1);

    // Verify demo smallWave, hub-gated Smart Hub sync, and portrait secondary views preserve playback with zero QML warnings.
    QVERIFY(!studio.state(0).value("smallWave").toString().isEmpty());
    const int tickBefore = live->property("stateTick").toInt();
    live->setProperty("hubOpen", true);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("stateTick").toInt() != tickBefore, 500);
    QVERIFY(studio.state(0).value("playing").toBool());
    live->setProperty("hubOpen", false);
    window->resize(390, 844);
    for (int ws : {2, 3, 4, 0}) {
      window->setProperty("activeWorkspace", ws);
      QTest::qWait(80);
      QVERIFY(studio.state(0).value("playing").toBool());
    }
    window->resize(1200, 780);

    // 2. Also verify untouched build-106 Main.qml compiles & loads cleanly against authoritative StudioBackend
    QQmlApplicationEngine mainEngine;
    mainEngine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    mainEngine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    const QUrl mainQmlUrl = QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("Main.qml")));
    mainEngine.load(mainQmlUrl);
    QVERIFY2(!mainEngine.rootObjects().isEmpty(), "Untouched build-106 Main.qml failed to load");

    // 3. Switch DJ Mode -> Concert Mode -> Stage View -> DJ Mode: playback MUST remain uninterrupted!
    studio.setConcertMode(true);
    QVERIFY(studio.concertMode());
    QVERIFY(studio.state(0).value("playing").toBool());
    studio.setStageView(true);
    QVERIFY(studio.stageView());
    QVERIFY(studio.state(0).value("playing").toBool());
    studio.setStageView(false);
    studio.setConcertMode(false);
    QVERIFY(studio.state(0).value("playing").toBool());

    // 4. Verify real audio frames flow from authoritative AudioEngine while modes switch
    djfila::EngineAudioIoDevice io(&studio.audioEngine(), &studio.soundcheckEngine(), nullptr);
    io.startStream();
    const QByteArray block = io.read(256 * 2 * sizeof(float));
    QCOMPARE(block.size(), static_cast<qsizetype>(256 * 2 * sizeof(float)));
    const auto* floats = reinterpret_cast<const float*>(block.constData());
    float peak = 0.0f;
    for (int i = 0; i < 512; ++i) peak = std::max(peak, std::abs(floats[i]));
    QVERIFY2(peak > 0.05f, "Expected real audio output from authoritative native AudioEngine");

    // 5. Verify Emergency Mic Mute, Safe Mode, Plugin Rack & Soundcheck safety
    studio.applyMicPreset(0, QStringLiteral("Concert Vocals"));
    QVERIFY(studio.micRackSlots(0).size() >= 4);
    QVERIFY(studio.editPlugin(0,3,"wet",0.22));
    QVERIFY(!studio.editPlugin(0,3,"unknown",0.4));
    QVERIFY(!studio.editPlugin(0,3,"wet",std::numeric_limits<double>::infinity()));
    bool wet=false;
    for (auto control:studio.pluginControls(0,3)) {
      auto row=control.toMap();
      if (row["key"]=="wet") wet=std::abs(row["current"].toDouble()-0.22)<1e-5;
    }
    QVERIFY(wet);
    studio.setEmergencyMicMute(true);
    QVERIFY(studio.emergencyMicMute());
    studio.setSafeMode(true);
    QVERIFY(studio.safeMode());
    QVERIFY(studio.state(0).value("playing").toBool()); // Safe Mode preserves music playback!
    studio.soundcheckActivateTone(1, 1000.0, 0.0);
    QVERIFY(studio.soundcheckStatus().value("testToneDb").toDouble() <= -12.0);
    studio.soundcheckStopTone();

    // 6. Verify Multitrack background WAV recording from native backend
    QVERIFY(studio.startMultitrackRecording(QDir::tempPath(), false));
    QVERIFY(studio.recording());
    studio.stopMultitrackRecording();
    QVERIFY(!studio.recording());

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML load warnings/errors");
  }

  void testTempoNotificationsCoalesceWithoutLosingRate() {
    auto studioStorage=std::make_unique<djfila::StudioBackend>();
    auto& studio=*studioStorage;
    QVERIFY(studio.loadDemoTracks());
    studio.perform({{"id",0},{"op","play"},{"value",1}});
    QVERIFY(studio.state(0).value("playing").toBool());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine,&QQmlApplicationEngine::warnings,this,[&](const QList<QQmlError>& w) { warnings.append(w); });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->resize(844,390);
    QTest::qWait(1100);
    const auto findVisual=[](auto&& self,QQuickItem* item,const QString& name)->QQuickItem* {
      if (!item) return nullptr;
      if (item->objectName()==name) return item;
      for (auto* child:item->childItems()) if (auto* found=self(self,child,name)) return found;
      return nullptr;
    };
    auto* concert=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomConcertMode"));
    auto* matrix=findVisual(findVisual,window->contentItem(),QStringLiteral("phantomOutputMatrix"));
    QVERIFY(concert && matrix);
    auto* input=findVisual(findVisual,concert,QStringLiteral("phantomConcertInputSelector"));
    auto* output=findVisual(findVisual,matrix,QStringLiteral("phantomOutputSelector"));
    QVERIFY(input && output);
    QVERIFY(!concert->isVisible());
    QVERIFY(!matrix->isVisible());
    QSignalSpy changed(&studio,&djfila::StudioBackend::changed);
    QSignalSpy concertCaps(concert,SIGNAL(hwCapsChanged()));
    QSignalSpy matrixCaps(matrix,SIGNAL(hardwareChanged()));
    QSignalSpy inputModels(input,SIGNAL(modelChanged()));
    QSignalSpy outputModels(output,SIGNAL(modelChanged()));
    QVERIFY(changed.isValid() && concertCaps.isValid() && matrixCaps.isValid() &&
            inputModels.isValid() && outputModels.isValid());

    // Old path performed 2,048 synchronous changed() deliveries here, one
    // for each raw drag event, including hidden audio-device ComboBox churn.
    // This path must notify once at the tail, without delaying engine controls.
    for (int i=0;i<2048;++i)
      studio.perform({{"id",0},{"op","tempo"},{"value",0.5+(i%151)*0.01}});
    studio.perform({{"id",0},{"op","tempo"},{"value",1.291}});
    QCOMPARE(changed.count(),0);
    QVERIFY(std::abs(studio.state(0).value("speed").toDouble()-1.291)<1e-5);
    QTRY_COMPARE_WITH_TIMEOUT(changed.count(),1,1000);
    QCOMPARE(concertCaps.count(),0);
    QCOMPARE(matrixCaps.count(),0);
    QCOMPARE(inputModels.count(),0);
    QCOMPARE(outputModels.count(),0);

    // Discrete edits retain their synchronous signal semantics even during a burst.
    studio.perform({{"id",0},{"op","tempo"},{"value",0.8}});
    studio.perform({{"id",0},{"op","filter"},{"value",0.2}});
    QCOMPARE(changed.count(),2);
    QTRY_COMPARE_WITH_TIMEOUT(changed.count(),3,1000);

    // Verify the same coalescing when actual transport ownership is active,
    // not merely when performing a cold control edit.
    auto& io=studio.audioIo();
    io.startStream(256,2,48000,djfila::DevicePcm::Int16,2048);
    io.setRealtimeActive(true);
    changed.clear();
    studio.perform({{"id",1},{"op","play"},{"value",1}});
    changed.clear();
    QByteArray packet(2048*4,0);
    const qint64 start=studio.state(0).value("frame").toLongLong();
    for (int burst=0;burst<6;++burst) {
      for (int i=0;i<256;++i)
        studio.perform({{"id",0},{"op","tempo"},{"value",0.5+(i%151)*0.01}});
      studio.perform({{"id",0},{"op","tempo"},{"value",1.291}});
      QCOMPARE(io.pullTransport(packet.data(),packet.size()),qint64(packet.size()));
      QTRY_VERIFY_WITH_TIMEOUT(changed.count()>=burst+1,1000);
    }
    QVERIFY(changed.count()<=6);
    QCOMPARE(io.rejectedControls(),quint64(0));
    QVERIFY(std::abs(studio.state(0).value("speed").toDouble()-1.291)<1e-5);
    QVERIFY(studio.state(0).value("playing").toBool());
    QVERIFY(studio.state(1).value("playing").toBool());
    QVERIFY(studio.state(0).value("frame").toLongLong()>start);
    io.setRealtimeActive(false);
    io.stopStream();

    // Hidden workspaces receive no unrelated hardware/model refreshes.
    QCOMPARE(concertCaps.count(),0);
    QCOMPARE(matrixCaps.count(),0);
    QCOMPARE(inputModels.count(),0);
    QCOMPARE(outputModels.count(),0);

    // Re-entering a workspace refreshes current state, but does not rebuild
    // its unchanged device model on each subsequent changed() notification.
    window->setProperty("activeWorkspace",1);
    QTRY_VERIFY_WITH_TIMEOUT(concert->isVisible() && concertCaps.count()>0,1000);
    const auto concertBefore=concertCaps.count();
    studio.perform({{"id",0},{"op","tempo"},{"value",1.0}});
    QTRY_VERIFY_WITH_TIMEOUT(concertCaps.count()>concertBefore,1000);
    QCOMPARE(inputModels.count(),0);
    window->setProperty("activeWorkspace",5);
    QTRY_VERIFY_WITH_TIMEOUT(matrix->isVisible() && matrixCaps.count()>0,1000);
    const auto matrixBefore=matrixCaps.count();
    const auto hiddenConcertBefore=concertCaps.count();
    studio.perform({{"id",0},{"op","tempo"},{"value",1.1}});
    QTRY_VERIFY_WITH_TIMEOUT(matrixCaps.count()>matrixBefore,1000);
    QCOMPARE(concertCaps.count(),hiddenConcertBefore);
    QCOMPARE(outputModels.count(),0);
    if (!warnings.isEmpty()) for (const auto& w:warnings) qWarning() << "QML warning:" << w.toString();
    QVERIFY2(warnings.isEmpty(),"Unexpected QML warnings during tempo notification test");
    qInfo() << "Tempo notification pressure: 2049 raw edits -> 1 changed delivery;"
                " 6 transport bursts -> at most 6 deliveries; hidden hardware/model refreshes -> 0";
  }

  void testLockFreeLiveEditsAndSoundboardAndScenes() {
    {
      auto studioStorage = std::make_unique<djfila::StudioBackend>();
      auto& studio = *studioStorage;
      QVERIFY(studio.loadDemoTracks());
      studio.applyMicPreset(0, QStringLiteral("Concert Vocals"));
      studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
      QVERIFY(studio.state(0).value("playing").toBool());

      auto& io = studio.audioIo();
      io.startStream(256, 2);
      io.setRealtimeActive(true);

      // 1. Concurrent audio callback reads while UI hammers plugin edits, bypasses, meters, and output routing
      std::atomic<bool> stop{false};
      std::atomic<int> blocksRead{0};
      std::atomic<int> silentBlocks{0};
      std::atomic<int> nonFinite{0};
      std::thread audioThread([&] {
        while (!stop.load(std::memory_order_relaxed)) {
          const QByteArray blk = io.read(256 * 2 * sizeof(float));
          if (blk.size() != static_cast<qsizetype>(256 * 2 * sizeof(float))) continue;
          const auto* f = reinterpret_cast<const float*>(blk.constData());
          float pk = 0.0f;
          for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(f[i])) nonFinite.fetch_add(1, std::memory_order_relaxed);
            pk = std::max(pk, std::abs(f[i]));
          }
          if (pk < 1e-4f) silentBlocks.fetch_add(1, std::memory_order_relaxed);
          blocksRead.fetch_add(1, std::memory_order_relaxed);
        }
      });
      struct JoinGuard {
        std::atomic<bool>& s;
        std::thread& t;
        ~JoinGuard() { s.store(true, std::memory_order_relaxed); if (t.joinable()) t.join(); }
      } joinGuard{stop, audioThread};

      for (int i = 0; i < 80; ++i) {
        QVERIFY(studio.editPlugin(0, 3, QStringLiteral("wet"), 0.15 + 0.005 * (i % 20)));
        studio.micSetPluginBypass(0, 3, (i & 1) != 0);
        const auto m = studio.micMeters();
        QVERIFY(m.contains(QStringLiteral("input")));
        QVERIFY(m.contains(QStringLiteral("output")));
        QVERIFY(io.setPair(0, 1, 0.85f + 0.001f * (i % 15)));
        studio.perform({{"id",0},{"op","tempo"},{"value",0.95+0.002*(i%30)}});
        studio.perform({{"id",0},{"op","filter"},{"value",0.10+0.002*(i%20)}});
        studio.perform({{"id",0},{"op","level"},{"k",3},{"value",0.85+0.006*(i%20)}});
        studio.perform({{"id",0},{"op","wheel"},{"drag",bool(i%2==0)},{"bend",0.5}});
        studio.perform({{"id",4},{"op","level"},{"k",0},{"value",0.25+0.005*(i%40)}});
        QVERIFY(studio.state(0).value("ready").toBool());
        QVERIFY(studio.diagnosticsMap().contains("controlQueueRejected"));
      }
      while (blocksRead.load(std::memory_order_relaxed) < 24) {
        std::this_thread::yield();
      }
      stop.store(true, std::memory_order_relaxed);
      audioThread.join();
      io.setRealtimeActive(false);

      QCOMPARE(io.editConflicts.load(), quint64(0));
      QCOMPARE(io.rejectedControls(), quint64(0));
      QVERIFY(!studio.state(0).value("scratching").toBool());
      QCOMPARE(silentBlocks.load(), 0);
      QCOMPARE(nonFinite.load(), 0);
      QVERIFY(blocksRead.load() >= 24);

      // 2. Native SoundboardEngine pad triggering + Live.qml sampler op + Stop-All-Samples
      studio.perform({{"id", 0}, {"op", "play"}, {"value", 0}});
      QVERIFY(!studio.state(0).value("playing").toBool());
      studio.setSoundboardVolume(0.75);
      QVERIFY(std::abs(studio.soundboardVolume() - 0.75) < 1e-5);
      studio.triggerSampler(0);
      const QByteArray sbBlk = io.read(256 * 2 * sizeof(float));
      const auto* sbF = reinterpret_cast<const float*>(sbBlk.constData());
      float sbPeak = 0.0f;
      for (int i = 0; i < 512; ++i) sbPeak = std::max(sbPeak, std::abs(sbF[i]));
      QVERIFY2(sbPeak > 0.02f, "Expected audible native soundboard output from pad 0");

      studio.stopAllSamples();
      const QByteArray afterStop = io.read(256 * 2 * sizeof(float));
      const auto* stopF = reinterpret_cast<const float*>(afterStop.constData());
      float stopPeak = 0.0f;
      for (int i = 0; i < 512; ++i) stopPeak = std::max(stopPeak, std::abs(stopF[i]));
      QVERIFY2(stopPeak < 1e-4f, "Expected silence after stopAllSamples()");

      studio.perform({{"op", "sampler"}, {"k", 6}});
      const QByteArray kickBlk = io.read(256 * 2 * sizeof(float));
      const auto* kickF = reinterpret_cast<const float*>(kickBlk.constData());
      float kickPeak = 0.0f;
      for (int i = 0; i < 512; ++i) kickPeak = std::max(kickPeak, std::abs(kickF[i]));
      QVERIFY2(kickPeak > 0.02f, "Expected audible native soundboard output via perform(sampler)");
      studio.stopAllSamples();
      io.stopStream();

      // 3. Save Concert Scene to SQLite (verifying conservative gain cap <= 0.85)
      studio.setMicGain(0, 1.35);
      studio.setMicEq(0, 100.0, 2.5, -1.5, 3.0);
      studio.micSetPluginBypass(0, 3, true);
      studio.setSoundboardVolume(0.62);
      QVERIFY(studio.saveConcertScene(QStringLiteral("Festival Main")));
      QVERIFY(studio.concertScenes().contains(QStringLiteral("Festival Main")));
    }

    // 4. Restart StudioBackend and verify Concert Scene recall restores state without stopping playback
    auto restoredStorage = std::make_unique<djfila::StudioBackend>();
    auto& restored = *restoredStorage;
    QVERIFY(restored.loadDemoTracks());
    QVERIFY(restored.concertScenes().contains(QStringLiteral("Festival Main")));
    restored.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QVERIFY(restored.state(0).value("playing").toBool());

    restored.setMicGain(0, 0.3);
    restored.setMicEq(0, 80.0, 0.0, 0.0, 0.0);
    restored.setSoundboardVolume(0.2);

    QVERIFY(restored.recallConcertScene(QStringLiteral("Festival Main")));
    QVERIFY(restored.state(0).value("playing").toBool());
    QVERIFY(std::abs(restored.audioEngine().mic(0).gain.target() - 0.85f) < 1e-4f);
    QVERIFY(std::abs(restored.audioEngine().mic(0).hpfHz - 100.0f) < 1e-4f);
    QVERIFY(std::abs(restored.audioEngine().mic(0).eqLowDb - 2.5f) < 1e-4f);
    QVERIFY(std::abs(restored.audioEngine().mic(0).eqMidDb - (-1.5f)) < 1e-4f);
    QVERIFY(std::abs(restored.audioEngine().mic(0).eqHighDb - 3.0f) < 1e-4f);
    QVERIFY(std::abs(restored.soundboardVolume() - 0.62) < 1e-4);
    const auto rackSlots = restored.micRackSlots(0);
    QVERIFY(rackSlots.size() >= 4);
    QVERIFY(rackSlots[3].toMap().value(QStringLiteral("bypass")).toBool());

    QVERIFY(restored.deleteConcertScene(QStringLiteral("Festival Main")));
    QVERIFY(!restored.concertScenes().contains(QStringLiteral("Festival Main")));
  }

  void testNativeReadinessResponsiveAndPhantomSense() {
    // 1. Self-contained QRC resource verification (zero desktop build-directory dependency)
    QVERIFY(QFile::exists(QStringLiteral(":/phantom/AppRoot.qml")));
    QVERIFY(QFile::exists(QStringLiteral(":/phantom/PhantomPerformance.qml")));
    QVERIFY(QFile::exists(QStringLiteral(":/phantom/assets/Phantom_Logo.png")));
    QVERIFY(QFile::exists(QStringLiteral(":/phantom/assets/Phantom_Emblem.png")));

    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    // 2. Authoritative readiness guard: unloaded deck MUST NOT report playing == true
    QVERIFY(!studio.state(2).value("ready").toBool());
    studio.action(2, 1);
    QVERIFY(!studio.state(2).value("playing").toBool());
    studio.perform({{"id", 2}, {"op", "play"}, {"value", 1}});
    QVERIFY(!studio.state(2).value("playing").toBool());

    QVERIFY(studio.loadDemoTracks());
    QVERIFY(studio.state(0).value("ready").toBool());
    QVERIFY(studio.state(1).value("ready").toBool());
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.state(0).value("playing").toBool());

    // 3. Load embedded qrc:/phantom/AppRoot.qml & stress-test orientation/resizing while playing
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral("qrc:/phantom"));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl(QStringLiteral("qrc:/phantom/AppRoot.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Embedded qrc:/phantom/AppRoot.qml failed to load");

    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    const QList<QSize> viewports = {
      QSize(320, 580), QSize(360, 640), QSize(390, 844), QSize(430, 932),
      QSize(640, 360), QSize(844, 390), QSize(932, 430), QSize(1280, 720)
    };
    for (const QSize& sz : viewports) {
      window->resize(sz);
      QTest::qWait(40);
      // Playback MUST NEVER pause or unload across portrait/landscape/desktop transitions!
      QVERIFY(studio.state(0).value("playing").toBool());
      QVERIFY(studio.state(0).value("ready").toBool());
    }
    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "QRC QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings across all responsive viewports");

    // 4. Phantom Sense: Tempo Matched vs Beat Aligned vs Phrase Aligned separation
    auto& eng = studio.audioEngine();
    eng.deck(0).bpm = 124.0f; eng.deck(0).rate = 1.0f;
    eng.deck(1).bpm = 124.0f; eng.deck(1).rate = 1.0f;
    const double beatFrames = (60.0 / 124.0) * 48000.0;
    QVERIFY(eng.deck(0).loopEnabled); QVERIFY(eng.deck(1).loopEnabled);
    eng.deck(0).loopEnabled=false; eng.deck(1).loopEnabled=false;
    eng.deck(0).keyLock=false; eng.deck(1).keyLock=false;
    eng.deck(0).playhead=0.0; eng.deck(1).playhead=0.0;
    QVERIFY(studio.setDownbeatHere(0)); QVERIFY(studio.setDownbeatHere(1));
    eng.deck(1).playhead = beatFrames * 0.5; // Half-beat off -> Tempo matched ONLY
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(), 1);
    QCOMPARE(studio.deckSyncState(0).value("label").toString(), QStringLiteral("Tempo"));

    eng.deck(1).playhead = beatFrames * 2.0; // 2 beats off -> Beat aligned, NOT Phrase aligned
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(), 2);
    QCOMPARE(studio.deckSyncState(0).value("label").toString(), QStringLiteral("Beat"));

    eng.deck(1).playhead = 0.0; // Same phrase -> Phrase aligned
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(), 3);
    QCOMPARE(studio.deckSyncState(0).value("label").toString(), QStringLiteral("Phrase"));

    // Demo loops must not be misreported as phase-aligned.
    eng.deck(0).loopEnabled=true; eng.deck(1).loopEnabled=true;
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),1);
    QCOMPARE(studio.deckSyncState(0).value("label").toString(),QStringLiteral("Tempo"));
    eng.deck(0).loopEnabled=false; eng.deck(1).loopEnabled=false;
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),3);

    // Different source BPMs can still have identical beat phase after pitch
    // matching. The source-frame grid must use its unpitched BPM.
    eng.deck(1).bpm = 100.0f; eng.deck(1).rate = 1.24f;
    eng.deck(0).playhead = beatFrames * 0.75;
    eng.deck(1).playhead = 48000.0 * 60.0 / 100.0 * 0.75;
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(), 3);
    eng.deck(1).keyLock=true;
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),1);
    QCOMPARE(studio.deckSyncState(0).value("label").toString(),QStringLiteral("Tempo"));
    eng.deck(1).keyLock=false;
    QCOMPARE(studio.deckSyncState(0).value("state").toInt(),3);
    eng.deck(1).bpm = 124.0f; eng.deck(1).rate = 1.0f;
    eng.deck(0).playhead = 0.0; eng.deck(1).playhead = 0.0;

    // 5. Beat-grid correction tools preserve manual override
    QVERIFY(studio.halfBpm(0));
    QVERIFY(std::abs(studio.state(0).value("bpm").toDouble() - 62.0) < 0.05);
    QVERIFY(studio.state(0).value("gridConfirmed").toBool());
    QVERIFY(studio.doubleBpm(0));
    QVERIFY(std::abs(studio.state(0).value("bpm").toDouble() - 124.0) < 0.05);
    QVERIFY(studio.nudgeGrid(0, 15.0));

    // 6. Private Headphone Transition Preview: honest route check + EXACT 0.0f Master bleed & audible Headphone cue!
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 4}, {"op", "level"}, {"k", 0}, {"value", 0.5}}); // Center crossfader!
    QVERIFY2(!studio.startTransitionPreview(0, 1), "Preview must decline without a verified headphone bus or Split Cue");

    djfila::HardwareCapabilities caps4;
    caps4.physicalOutputChannels = 4;
    eng.setHardwareCapabilities(caps4);
    // Four channels advertised alone is insufficient: a real headphone route
    // must be mapped. This opens only the deterministic test QIODevice, not hardware.
    studio.audioIo().startStream(256,4);
    QVERIFY(!studio.startTransitionPreview(0, 1));
    QVERIFY(studio.audioIo().setPair(1,2,1.f));
    QVERIFY(studio.startTransitionPreview(0, 1));
    QCOMPARE(studio.transitionPreviewDeck(), 1);
    QVERIFY(studio.state(1).value("cuePreview").toBool());

    std::vector<float> mL(256, 0.0f), mR(256, 0.0f), hpL(256, 0.0f), hpR(256, 0.0f);
    djfila::EngineOutputs out;
    out.masterL = mL.data(); out.masterR = mR.data();
    out.headphoneL = hpL.data(); out.headphoneR = hpR.data();
    eng.process(nullptr, 0, nullptr, nullptr, nullptr, nullptr, out, 256);

    float masterPeak = 0.0f, hpPeak = 0.0f;
    for (int i = 0; i < 256; ++i) {
      masterPeak = std::max(masterPeak, std::max(std::abs(mL[i]), std::abs(mR[i])));
      hpPeak = std::max(hpPeak, std::max(std::abs(hpL[i]), std::abs(hpR[i])));
    }
    QVERIFY2(masterPeak == 0.0f, "Private transition preview MUST have zero bleed onto Master output!");
    QVERIFY2(hpPeak > 0.05f, "Private transition preview MUST produce audible signal in Headphones!");

    studio.stopTransitionPreview();
    studio.audioIo().stopStream();
    QCOMPARE(studio.transitionPreviewDeck(), -1);
    QVERIFY(!studio.state(1).value("cuePreview").toBool());
    QVERIFY(!studio.state(1).value("playing").toBool());

    studio.audioIo().startStream(256,4);
    QVERIFY(studio.audioIo().setPair(1,2,1.f));
    // A currently audible deck must never be sought, muted, or changed to
    // private cue, even with a valid headphone route.
    studio.perform({{"id",1},{"op","play"},{"value",1}});
    eng.deck(1).playhead=1234.;
    const bool originalPfl=eng.deck(1).pfl;
    QVERIFY(!studio.startTransitionPreview(0,1));
    QCOMPARE(studio.transitionPreviewDeck(),-1);
    QCOMPARE(eng.deck(1).playhead,1234.);
    QCOMPARE(eng.deck(1).pfl,originalPfl);
    QVERIFY(eng.deck(1).playing);
    QVERIFY(!eng.deck(1).cuePreviewOnly);
    {
      float l[256]{},r[256]{};
      djfila::EngineOutputs audible{};audible.masterL=l;audible.masterR=r;
      bool heard=false;
      for(int block=0;block<4;++block) {
        eng.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,audible,256);
        heard|=std::any_of(l,l+256,[](float x){return std::abs(x)>0.01f;});
      }
      QVERIFY(heard);
    }
    studio.perform({{"id",1},{"op","play"},{"value",0}});
    // A queued Play also blocks preview even before the render snapshot changes.
    studio.audioIo().setRealtimeActive(true);
    QVERIFY(studio.audioIo().submitControl({djfila::AudioControlOp::Play,1,0,0,0,0,true}));
    QVERIFY(!studio.startTransitionPreview(0,1));
    QCOMPARE(studio.transitionPreviewDeck(),-1);
    QByteArray pendingPlayPacket(256*4*sizeof(float),0);
    QCOMPARE(studio.audioIo().pullTransport(pendingPlayPacket.data(),pendingPlayPacket.size()),qint64(pendingPlayPacket.size()));
    QVERIFY(studio.state(1).value("playing").toBool());
    QVERIFY(!studio.state(1).value("cuePreview").toBool());
    studio.audioIo().setRealtimeActive(false);
    studio.perform({{"id",1},{"op","play"},{"value",0}});
    studio.setControlsLocked(true);
    QVERIFY(!studio.startTransitionPreview(0,1));
    studio.setControlsLocked(false);
    QVERIFY(studio.startTransitionPreview(0,1));
    // Rejecting an invalid second target must not stop an existing preview.
    studio.perform({{"id",0},{"op","play"},{"value",1}});
    QVERIFY(!studio.startTransitionPreview(1,0));
    QCOMPARE(studio.transitionPreviewDeck(),1);
    QVERIFY(studio.state(1).value("cuePreview").toBool());
    QVERIFY(studio.state(0).value("playing").toBool());
    studio.perform({{"id",0},{"op","play"},{"value",0}});
    studio.stopTransitionPreview();
    studio.audioIo().stopStream();
    QCOMPARE(studio.transitionPreviewDeck(),-1);
    // 7. Recommendations capped <= 3 & dismissible; actionable alerts deduplicated
    QVERIFY(studio.smartRecommendations(0).size() <= 3);
    studio.dismissRecommendation(QStringLiteral("/fake/path.wav"));
    studio.clearDismissedRecommendations();
    studio.dismissAlert(QStringLiteral("clipping"));

    // 8. Native UpdateVerifier: Ed25519 manifest + SHA-256 + downgrade/tamper rejection + newest-two atomic staging
    QTemporaryDir updDir;
    QVERIFY(updDir.isValid());
    const QString fakeApk = updDir.filePath("PHANTOM-candidate.apk");
    {
      QFile f(fakeApk);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("PK\x03\x04PHANTOM_TEST_PAYLOAD_V110");
    }
    qint64 apkSize = 0;
    const QString sha = djfila::UpdateVerifier::sha256FileHex(fakeApk, &apkSize);
    QCOMPARE(sha.size(), 64);
    QVERIFY(apkSize > 0);

    const auto relKey = djfila::DeviceIdentity::generate();
    const QByteArray manifest = QJsonDocument(QJsonObject{
      {"applicationId", "org.filadj.studio"},
      {"versionName", "0.7.1"},
      {"versionCode", 110},
      {"fileSize", apkSize},
      {"sha256", sha}
    }).toJson(QJsonDocument::Compact);
    std::array<std::uint8_t, 64> sig{};
    QVERIFY(relKey.sign(reinterpret_cast<const std::uint8_t*>(manifest.constData()),
                        static_cast<std::size_t>(manifest.size()), sig));
    const QByteArray sigBa(reinterpret_cast<const char*>(sig.data()), 64);

    // Valid newer signed update passes
    const auto okInfo = djfila::UpdateVerifier::verifySignedManifestAndApk(
        manifest, sigBa, relKey.pubKey, fakeApk, QStringLiteral("org.filadj.studio"), 109);
    QVERIFY2(okInfo.valid, qPrintable(okInfo.error));
    QCOMPARE(okInfo.versionCode, 110);

    // Downgrade / equal versionCode MUST fail
    QVERIFY(!djfila::UpdateVerifier::verifySignedManifestAndApk(
        manifest, sigBa, relKey.pubKey, fakeApk, QStringLiteral("org.filadj.studio"), 110).valid);

    // Wrong applicationId MUST fail
    QVERIFY(!djfila::UpdateVerifier::verifySignedManifestAndApk(
        manifest, sigBa, relKey.pubKey, fakeApk, QStringLiteral("com.other.app"), 109).valid);

    // Tampered signature MUST fail
    QByteArray badSig = sigBa;
    badSig[0] = static_cast<char>(badSig[0] ^ 0xff);
    QVERIFY(!djfila::UpdateVerifier::verifySignedManifestAndApk(
        manifest, badSig, relKey.pubKey, fakeApk, QStringLiteral("org.filadj.studio"), 109).valid);

    // Atomic newest-two staging retains only 111 & 112 (purges 110)
    const QString stageDir = updDir.filePath("staged");
    QString err;
    QVERIFY(!djfila::UpdateVerifier::stageNewestTwoAtomic(fakeApk, stageDir, 110, err).isEmpty());
    QVERIFY(!djfila::UpdateVerifier::stageNewestTwoAtomic(fakeApk, stageDir, 111, err).isEmpty());
    QVERIFY(!djfila::UpdateVerifier::stageNewestTwoAtomic(fakeApk, stageDir, 112, err).isEmpty());
    const auto remaining = QDir(stageDir).entryList({"PHANTOM-build-*.apk"}, QDir::Files, QDir::Name);
    QCOMPARE(remaining.size(), 2);
    QVERIFY(remaining.contains(QStringLiteral("PHANTOM-build-000111.apk")));
    QVERIFY(remaining.contains(QStringLiteral("PHANTOM-build-000112.apk")));
  }

  void testDeckEchoExistingControlsAndAudibleOutput() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    QVERIFY(studio.loadDemoTracks());
    studio.action(0,-2);studio.action(1,-2);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine,&QQmlApplicationEngine::warnings,this,[&](const QList<QQmlError>& w){warnings.append(w);});
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath("AppRoot.qml")));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
    window->setProperty("splashVisible",false);
    window->resize(1280,800);window->show();QTest::qWait(160);
    auto find=[](auto&& self,QQuickItem* root,const QString& name)->QQuickItem* {
      if(!root)return nullptr;if(root->objectName()==name)return root;
      for(auto* child:root->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto lookup=[&](const QString& name){return find(find,window->contentItem(),name);};
    auto* live=lookup("phantomOriginalLive");QVERIFY(live);
    live->setProperty("touchMixer",false);
#ifdef Q_OS_WIN
    auto* dock=lookup("phantomDesktopLibraryDock");QVERIFY(dock);
    QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && dock->height()>=140,1500);
    const qreal dockedHeight=live->height();
#endif
    live->setProperty("hubOpen",true);
#ifdef Q_OS_WIN
    QTRY_VERIFY_WITH_TIMEOUT(!dock->isVisible() && live->height()>dockedHeight,1500);
    QVERIFY(window->property("desktopLibraryOpen").toBool());
    const qreal expandedHeight=live->height();
    // Allow SplitView to settle before mapping physical pointer coordinates.
    (void)window->grabWindow();
#endif
    auto* dial=lookup("phantomDeck0EchoDial");QVERIFY(dial);
    QTRY_VERIFY_WITH_TIMEOUT(dial->isVisible()&&dial->isEnabled(),1500);
    // Exercise the actual desktop pointer path; offscreen keyboard focus
    // is not reliable on the CI platform. Assert the user-driven signal
    // and authoritative backend value, not a direct property write.
    QSignalSpy moved(dial,SIGNAL(moved()));
    QVERIFY(moved.isValid());
    const QPoint start=dial->mapToScene(QPointF(dial->width()*.5,dial->height()*.18)).toPoint();
    const QPoint finish=dial->mapToScene(QPointF(dial->width()*.82,dial->height()*.25)).toPoint();
    QVERIFY(QRect(QPoint(),window->size()).contains(start));
    QVERIFY(QRect(QPoint(),window->size()).contains(finish));
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
    QTest::mouseMove(window,finish,50);
    QTRY_VERIFY_WITH_TIMEOUT(moved.count()>0,1500);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("echo").toDouble()>.25,1500);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,finish);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(dial->property("value").toDouble()-studio.state(0).value("echo").toDouble())<.02,1500);
    QCOMPARE(studio.state(1).value("echo").toDouble(),0.);
    studio.setControlsLocked(true);QTRY_VERIFY_WITH_TIMEOUT(!dial->isEnabled(),1000);
    studio.setControlsLocked(false);QTRY_VERIFY_WITH_TIMEOUT(dial->isEnabled(),1000);
#ifdef Q_OS_WIN
    live->setProperty("hubOpen",false);
    QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && live->height()<=expandedHeight-140,1500);
    // Explicit library request from Hub must reveal the dock, not toggle the
    // remembered preference off. Keep actual pointer-path tests above intact.
    live->setProperty("hubOpen",true);
    QTRY_VERIFY_WITH_TIMEOUT(!dock->isVisible(),1500);
    QVERIFY(QMetaObject::invokeMethod(window,"toggleMusicLibrary"));
    QTRY_VERIFY_WITH_TIMEOUT(dock->isVisible() && !live->property("hubOpen").toBool(),1500);
    live->setProperty("hubOpen",true);
#endif
    live->setProperty("touchMixer",true);
    auto* touch=QTest::createTouchDevice();
    for(const QSize& size:{QSize(390,844),QSize(844,390)}) {
      window->resize(size);QTest::qWait(160);
      QTRY_VERIFY_WITH_TIMEOUT(lookup("phantomDeck0EchoFader")!=nullptr,1500);
      auto* fader=lookup("phantomDeck0EchoFader");auto* scroll=lookup("phantomTouchMixerScroll");QVERIFY(fader&&scroll);
      QTRY_VERIFY_WITH_TIMEOUT(fader->isVisible()&&fader->isEnabled(),1500);
      const qreal top=fader->mapToItem(scroll,QPointF()).y()+scroll->property("contentY").toDouble();
      const qreal maxY=std::max(0.,scroll->property("contentHeight").toDouble()-scroll->height());
      scroll->setProperty("contentY",std::clamp(top-8.,0.,maxY));
      QTest::qWait(100);
      const auto at=[&](double value){
        return fader->mapToScene(QPointF(11.+(fader->width()-22.)*value,fader->height()-16.)).toPoint();
      };
      QVERIFY(QRect(QPoint(),window->size()).contains(at(.05)));
      QVERIFY(QRect(QPoint(),window->size()).contains(at(.95)));
      QTest::touchEvent(window,touch).press(0,at(.05),window);
      QTest::touchEvent(window,touch).release(0,at(.05),window);
      QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("echo").toDouble()<.1,1500);
      QTest::touchEvent(window,touch).press(0,at(.95),window);
      QTest::touchEvent(window,touch).release(0,at(.95),window);
      QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("echo").toDouble()>.90,1500);
      QTRY_VERIFY_WITH_TIMEOUT(fader->property("shown").toDouble()>.90,1500);
      QCOMPARE(studio.state(1).value("echo").toDouble(),0.);
      studio.setSafeMode(true);QTRY_VERIFY_WITH_TIMEOUT(!fader->isEnabled(),1000);
      studio.setSafeMode(false);QTRY_VERIFY_WITH_TIMEOUT(fader->isEnabled(),1000);
    }
    // Retain the actual UI-selected amount, replace only the diagnostic
    // fixture's PCM with a synthetic impulse, inspect real engine output.
    auto& e=studio.audioEngine();
    std::vector<float> left(48000),right(48000);left[1024]=.3f;
    e.loadDeckBuffer(0,left,right,120);
    auto& d=e.deck(0);d.trim.reset(1.f);d.volume.reset(1.f);d.pfl=true;
    djfila::HardwareCapabilities caps;caps.physicalOutputChannels=4;e.setHardwareCapabilities(caps);
    e.setSplitCue(false,0.f);e.setCrossfader(0.f,djfila::CrossfaderCurve::Linear);
    studio.perform({{"id",0},{"op","play"},{"value",1}});
    auto render=[&]{
      std::array<float,2> peaks{};
      for(int block=0;block<55;++block) {
        float l[256]{},r[256]{},p[256]{},q[256]{};
        djfila::EngineOutputs out{};out.masterL=l;out.masterR=r;out.headphoneL=p;out.headphoneR=q;
        e.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
        for(int n=0;n<256;++n) {
          const int sample=block*256+n;
          if(sample>=1024&&sample<1100)peaks[0]=std::max(peaks[0],std::abs(p[n]));
          if(sample>=13024&&sample<13100)peaks[1]=std::max(peaks[1],std::abs(p[n]));
        }
      }
      return peaks;
    };
    const auto wet=render();QVERIFY(wet[0]>.1f && wet[1]>.05f);
    studio.setSafeMode(true);
    studio.perform({{"id",0},{"op","seek"},{"value",0.}});
    const auto safe=render();QVERIFY(safe[0]>.1f && safe[1]<.001f);
    studio.setSafeMode(false);
    studio.perform({{"id",0},{"op","echo"},{"value",0.}});
    studio.perform({{"id",0},{"op","seek"},{"value",0.}});
    const auto dry=render();QVERIFY(dry[0]>.1f && dry[1]<.001f);
    QCOMPARE(studio.deckTransportState(0).value("echo").toDouble(),0.);
    QVERIFY2(warnings.isEmpty(),"Echo controls must not introduce QML warnings");
  }

  void testBeatPadFxExistingControls() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    QVERIFY(studio.loadDemoTracks());
    studio.perform({{"id",0},{"op","loop"},{"k",4}});
    QVERIFY(!studio.state(0).value("loop").toBool());
    studio.perform({{"id",0},{"op","play"},{"value",1.}});
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine,&QQmlApplicationEngine::warnings,this,[&](const QList<QQmlError>& w){warnings.append(w);});
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath("AppRoot.qml")));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
    window->setProperty("splashVisible",false);window->resize(1280,800);window->show();QTest::qWait(160);
    auto find=[](auto&& self,QQuickItem* root,const QString& name)->QQuickItem* {
      if(!root)return nullptr;if(root->objectName()==name)return root;
      for(auto* child:root->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto item=[&](QString name){return find(find,window->contentItem(),name);};
    auto* live=item("phantomOriginalLive");QVERIFY(live);
    live->setProperty("touchMixer",false);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("padFxStart").toBool(),1500);
    auto* mode=item("phantomPadModeBtn0");QVERIFY(mode);
    const auto click=[&](QQuickItem* target){
      if(!target||!target->isVisible()||!target->isEnabled())return false;
      auto point=target->mapToScene(target->boundingRect().center()).toPoint();
      if(!QRect(QPoint(),window->size()).contains(point))return false;
      QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point);return true;
    };
    for(int i=0;i<3;++i){QVERIFY(click(mode));QTest::qWait(20);}
    auto* half=item("phantomDeck0FxPad0");auto* whole=item("phantomDeck0FxPad1");
    auto* dub=item("phantomDeck0FxPad2");auto* lp=item("phantomDeck0FxPad3");auto* hp=item("phantomDeck0FxPad4");
    auto* halfSpeed=item("phantomDeck0FxPad5");auto* back=item("phantomDeck0FxPad6");auto* off=item("phantomDeck0FxPad7");
    QVERIFY(half&&whole&&dub&&lp&&hp&&halfSpeed&&back&&off);QVERIFY(!back->isEnabled());
    QVERIFY(click(half));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),0,1000);
    QVERIFY(click(whole));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),1,1000);
    const auto manualFilter=studio.state(0).value("filter").toDouble();
    QVERIFY(click(dub));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),2,1000);
    QVERIFY(click(lp));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),3,1000);
    QVERIFY(click(hp));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),4,1000);
    QCOMPARE(studio.state(0).value("filter").toDouble(),manualFilter);
    QCOMPARE(studio.state(1).value("fxSlot").toInt(),-1);
    studio.setControlsLocked(true);QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),-1,1000);
    QTRY_VERIFY_WITH_TIMEOUT(!half->isEnabled()&&off->isEnabled(),1000);
    studio.setControlsLocked(false);
    live->setProperty("touchMixer",true);
    auto* touch=QTest::createTouchDevice();
    for(const QSize& size:{QSize(390,844),QSize(844,390)}) {
      window->resize(size);QTest::qWait(150);
      QTRY_VERIFY_WITH_TIMEOUT(half->isEnabled()&&off->isEnabled(),1000);
      auto touchPad=[&](QQuickItem* p){
        auto point=p->mapToScene(p->boundingRect().center()).toPoint();
        if(!QRect(QPoint(),window->size()).contains(point))return false;
        QTest::touchEvent(window,touch).press(0,point,window);
        QTest::touchEvent(window,touch).release(0,point,window);return true;
      };
      QVERIFY(touchPad(half));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),0,1000);
      QVERIFY(touchPad(dub));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),2,1000);
      QVERIFY(touchPad(lp));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),3,1000);
      QVERIFY(touchPad(hp));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),4,1000);
      QCOMPARE(studio.state(0).value("filter").toDouble(),manualFilter);
      QVERIFY(touchPad(off));QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("fxSlot").toInt(),-1,1000);
    }
    auto& io=studio.audioIo();io.startStream(256,2);io.setRealtimeActive(true);
    QByteArray packet(256*2*sizeof(float),0);
    auto pull=[&](){return io.pullTransport(packet.data(),packet.size())==qint64(packet.size());};
    auto serial=studio.state(0).value("backJumpSerial").toUInt();
    for(const QSize& size:{QSize(1280,800),QSize(390,844),QSize(844,390)}){
      window->resize(size);live->setProperty("touchMixer",size.width()<1000);QTest::qWait(150);
      studio.perform({{"id",0},{"op","keyLock"},{"value",1.}});
      QVERIFY(pull());
      QVERIFY(!studio.state(0).value("padFxHalfSpeed").toBool());
      studio.perform({{"id",0},{"op","keyLock"},{"value",0.}});
      studio.perform({{"id",0},{"op","tempo"},{"value",.75}});
      QVERIFY(pull());QVERIFY(!studio.state(0).value("padFxHalfSpeed").toBool());
      studio.perform({{"id",0},{"op","tempo"},{"value",1.25}});
      QVERIFY(pull());QTRY_VERIFY_WITH_TIMEOUT(halfSpeed->isEnabled(),1000);
      auto tap=[&](QQuickItem* pad){
        if(size.width()>=1000)return click(pad);
        auto point=pad->mapToScene(pad->boundingRect().center()).toPoint();
        if(!QRect(QPoint(),window->size()).contains(point))return false;
        QTest::touchEvent(window,touch).press(0,point,window);QTest::touchEvent(window,touch).release(0,point,window);return true;
      };
      QVERIFY(tap(halfSpeed));
      QVERIFY(pull());
      QCOMPARE(studio.state(0).value("fxPendingSlot").toInt(),5);
      for(int i=0;i<8;++i)QVERIFY(pull());
      QCOMPARE(studio.state(0).value("fxSlot").toInt(),5);
      QCOMPARE(studio.state(0).value("baseSpeed").toDouble(),1.25);
      QCOMPARE(studio.state(0).value("speed").toDouble(),.625);
      const auto halfBefore=studio.state(0).value("frame").toDouble();
      QVERIFY(pull());
      QVERIFY(std::abs(studio.state(0).value("frame").toDouble()-halfBefore-160.)<2.);
      QVERIFY(tap(off));for(int i=0;i<8;++i)QVERIFY(pull());
      QCOMPARE(studio.state(0).value("speed").toDouble(),1.25);
      QCOMPARE(studio.state(0).value("fxSlot").toInt(),-1);
      studio.perform({{"id",0},{"op","tempo"},{"value",1.}});
      studio.perform({{"id",0},{"op","seek"},{"value",.7}});
      QVERIFY(pull());QTRY_VERIFY_WITH_TIMEOUT(back->isEnabled(),1000);
      const double before=studio.state(0).value("frame").toDouble();
      if(size.width()>=1000)QVERIFY(click(back));
      else {
        auto point=back->mapToScene(back->boundingRect().center()).toPoint();
        QVERIFY(QRect(QPoint(),window->size()).contains(point));
        QTest::touchEvent(window,touch).press(0,point,window);QTest::touchEvent(window,touch).release(0,point,window);
      }
      for(int i=0;i<8;++i)QVERIFY(pull());
      ++serial;QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("backJumpSerial").toUInt(),serial,1000);
      QVERIFY(!studio.state(0).value("backJumpPending").toBool());
      QCOMPARE(studio.state(0).value("fxSlot").toInt(),-1);
      const double after=studio.state(0).value("frame").toDouble();
      QVERIFY(std::abs(after-(before+2048.-48000.*120./studio.state(0).value("bpm").toDouble()))<2.);
    }
    io.setRealtimeActive(false);io.stopStream();
    QVERIFY2(warnings.isEmpty(),"Beat Pad FX introduced QML warnings");
  }

  void testBack2bMediaCacheReadinessAndRefusal() {
    using namespace djfila;
    Media source(QStringLiteral("synthetic-cache"));
    source.length.store(Media::chunk*4);
    const auto initial=Media::chunk*2+20000;
    const auto target=initial-48000;
    source.requested.store(2);
    source.slots_[2].index=2;source.slots_[1].index=1;
    std::fill(source.slots_[2].pcm.begin(),source.slots_[2].pcm.end(),.12f);
    std::fill(source.slots_[1].pcm.begin(),source.slots_[1].pcm.end(),-.12f);
    QVERIFY(source.cachedForSeek(target));
    QCOMPARE(source.availability(target),PlaybackAvailability::Buffering);
    QCOMPARE(source.requested.load(),std::size_t(2));
    source.slots_[1].busy.test_and_set();QVERIFY(!source.cachedForSeek(target));source.slots_[1].busy.clear();
    QCOMPARE(source.requested.load(),std::size_t(2));
    auto owner=std::make_unique<AudioEngine>();auto& engine=*owner;engine.prepare(48000,256);
    auto& deck=engine.deck(0);deck.stream=&source;deck.playhead=double(initial);deck.playing=true;deck.bpm=120.f;
    RealtimeControlPlane plane;
    auto request=[&]{
      AudioControlCommand ask{AudioControlOp::PadFx,0,6.,double(deck.transportCueEpoch),120.,1.,true};
      ask.transportRevision=deck.transportRevision;return plane.submit(ask);
    };
    auto render=[&]{
      float l[256]{},r[256]{};EngineOutputs out{};out.masterL=l;out.masterR=r;
      engine.process(nullptr,0,nullptr,nullptr,nullptr,nullptr,out,256);
    };
    QVERIFY(request());plane.drain(engine);QVERIFY(deck.backJumpPending);
    QCOMPARE(source.requested.load(),std::size_t(2));
    // The destination was cached at admission, but is evicted before seek.
    source.slots_[1].index=SIZE_MAX;
    for(int i=0;i<8;++i)render();
    QCOMPARE(deck.playhead,double(initial+2048));QCOMPARE(deck.backJumpResult,4);
    QCOMPARE(deck.backJumpSerial,std::uint32_t(0));QCOMPARE(source.requested.load(),std::size_t(2));
    source.slots_[1].index=1;
    QVERIFY(request());plane.drain(engine);QVERIFY(deck.backJumpPending);
    for(int i=0;i<8;++i)render();
    QCOMPARE(deck.playhead,double(initial+4096-48000));QCOMPARE(deck.backJumpResult,2);
    QCOMPARE(deck.backJumpSerial,std::uint32_t(1));QCOMPARE(source.requested.load(),std::size_t(1));
  }

  void testLocalTransportCueButtonAndLifecycle() {
    auto storage=std::make_unique<djfila::StudioBackend>();auto& studio=*storage;
    QVERIFY(studio.loadDemoTracks());
    studio.action(0,-2);studio.action(1,-2);
    QVERIFY(studio.state(0).value("loop").toBool());
    // Demo loops must be explicitly left before a valid held audition.
    studio.perform({{"id",0},{"op","seek"},{"value",.1}});
    studio.perform({{"id",0},{"op","pad"},{"k",0}});
    const auto hot=studio.state(0).value("cues").toList().first().toDouble();
    studio.perform({{"id",0},{"op","seek"},{"value",.2}});
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"),&studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath("AppRoot.qml")));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
    window->setProperty("splashVisible",false);
    window->resize(844,390);window->show();QTest::qWait(160);
    auto find=[](auto&& self,QQuickItem* root,const QString& name)->QQuickItem* {
      if(!root)return nullptr;if(root->objectName()==name)return root;
      for(auto* child:root->childItems())if(auto* found=self(self,child,name))return found;
      return nullptr;
    };
    auto* live=find(find,window->contentItem(),QStringLiteral("phantomOriginalLive"));
    auto* key=find(find,window->contentItem(),QStringLiteral("phantomTransportCue0"));
    QVERIFY(live&&key&&key->isVisible()&&key->isEnabled());
    auto point=key->mapToScene(key->boundingRect().center()).toPoint();
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point);
    const qint64 cue=studio.state(0).value("transportCueFrame").toLongLong();
    QVERIFY(cue>0);
    QCOMPARE(studio.state(0).value("cues").toList().first().toDouble(),hot);
    QVERIFY(!studio.state(0).value("playing").toBool());
    // A loaded loop must refuse audition, not silently play through it.
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point);
    QVERIFY(!studio.state(0).value("transportCueHeld").toBool());
    QVERIFY(!studio.state(0).value("playing").toBool());
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point);
    studio.perform({{"id",0},{"op","loop"},{"k",4}});
    QVERIFY(!studio.state(0).value("loop").toBool());
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("transportCueHeld").toBool(),1000);
    QVERIFY(!studio.state(0).value("playing").toBool());
    QCOMPARE(studio.state(0).value("frame").toLongLong(),cue);
    auto* touch=QTest::createTouchDevice();
    QTest::touchEvent(window,touch).press(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::touchEvent(window,touch).release(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::touchEvent(window,touch).press(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    QTouchEvent cancelled(QEvent::TouchCancel,touch,Qt::NoModifier,QList<QEventPoint>{});
    QCoreApplication::sendEvent(window,&cancelled);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::touchEvent(window,touch).release(0,point,window);
    // Overlay or hidden deck invalidates a real held touch even without release.
    QTest::touchEvent(window,touch).press(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    live->setProperty("externalModalOpen",true);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::touchEvent(window,touch).release(0,point,window);
    live->setProperty("externalModalOpen",false);
    QTRY_VERIFY_WITH_TIMEOUT(key->isEnabled(),1000);
    QTest::touchEvent(window,touch).press(0,point,window);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    live->setVisible(false);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("transportCueHeld").toBool(),1000);
    QTest::touchEvent(window,touch).release(0,point,window);
    live->setVisible(true);
    QTRY_VERIFY_WITH_TIMEOUT(key->isVisible()&&key->isEnabled(),1000);
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("transportCueHeld").toBool(),1000);
    studio.setControlsLocked(true);
    QVERIFY(!studio.state(0).value("transportCueHeld").toBool());
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point);
    studio.setControlsLocked(false);
    QVERIFY(!studio.state(0).value("playing").toBool());
    QCOMPARE(studio.state(0).value("cues").toList().first().toDouble(),hot);
    // A stale release token from an earlier press cannot stop a new hold.
    const auto oldToken=studio.transportCue(0,true,0);QVERIFY(oldToken);
    QCOMPARE(studio.transportCue(0,false,oldToken),oldToken);
    const auto newToken=studio.transportCue(0,true,0);QVERIFY(newToken&&newToken!=oldToken);
    QCOMPARE(studio.transportCue(0,false,oldToken),quint32(0));
    QVERIFY(studio.state(0).value("transportCueHeld").toBool());
    QVERIFY(QMetaObject::invokeMethod(qGuiApp,"applicationStateChanged",Qt::DirectConnection,Q_ARG(Qt::ApplicationState,Qt::ApplicationHidden)));
    QVERIFY(!studio.state(0).value("transportCueHeld").toBool());
    QVERIFY(!studio.state(0).value("playing").toBool());
    QVERIFY(QMetaObject::invokeMethod(qGuiApp,"applicationStateChanged",Qt::DirectConnection,Q_ARG(Qt::ApplicationState,Qt::ApplicationActive)));
    QVERIFY(!studio.platformBackground_);
    // Actual backend stopOutput and queue drain with deterministic synthetic
    // transport (not a claim of testing a physical device or endpoint).
    auto& io=studio.audioIo();
    io.startStream(256,2);io.setRealtimeActive(true);
    QVERIFY(studio.transportCue(0,true,0));
    QByteArray packet(256*2*sizeof(float),0);
    QVERIFY(io.pullTransport(packet.data(),packet.size())>0);
    QVERIFY(studio.state(0).value("transportCueHeld").toBool());
    studio.stopOutput(QStringLiteral("Synthetic CUE output stop"));
    QVERIFY(!studio.state(0).value("transportCueHeld").toBool());
    QVERIFY(!studio.state(0).value("playing").toBool());
    QCOMPARE(studio.state(0).value("frame").toLongLong(),cue);
  }

  void testNativeMidiLearnAndControlDispatch() {
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    QVERIFY(studio.loadDemoTracks());
    studio.clearMidiMappings();

    // 1. MIDI Learn binds CC 8 -> crossfader & Note 36 -> deckA.play
    studio.startMidiLearn(QStringLiteral("mixer.crossfader"), QStringLiteral("fader"));
    QVERIFY(studio.midiStatus().value(QStringLiteral("learning")).toBool());
    studio.injectMidiMessage(0xB0, 8, 64, QStringLiteral("test-usb-midi"));
    QTest::qWait(20);
    QVERIFY(!studio.midiStatus().value(QStringLiteral("learning")).toBool());
    QCOMPARE(studio.midiMappings().size(), 1);

    studio.startMidiLearn(QStringLiteral("deckA.play"), QStringLiteral("button"));
    studio.injectMidiMessage(0x90, 36, 127, QStringLiteral("test-usb-midi"));
    QTest::qWait(20);
    QCOMPARE(studio.midiMappings().size(), 2);

    // 2. Injecting CC 8 = 127 drives authoritative AudioEngine crossfader to 1.0
    studio.injectMidiMessage(0xB0, 8, 127, QStringLiteral("test-usb-midi"));
    QTest::qWait(20);
    QVERIFY(std::abs(studio.value(0) - 1.0) < 1e-3);

    // 3. Injecting Note 36 = 127 toggles Deck A playback ON and emits LED feedback in monitor log
    QVERIFY(!studio.state(0).value(QStringLiteral("playing")).toBool());
    studio.injectMidiMessage(0x90, 36, 127, QStringLiteral("test-usb-midi"));
    QTest::qWait(20);
    QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
    const auto mon = studio.midiMonitorLog();
    QVERIFY(!mon.isEmpty());
    QVERIFY(mon.last().toMap().value(QStringLiteral("outgoing")).toBool());

    // 4. Profile JSON export/import round-trip
    const QString exported = studio.exportMidiProfile();
    QVERIFY(exported.contains(QStringLiteral("mixer.crossfader")));
    studio.clearMidiMappings();
    QCOMPARE(studio.midiMappings().size(), 0);
    QCOMPARE(studio.importMidiProfile(exported), 2);
    QCOMPARE(studio.midiMappings().size(), 2);

    // Actual local file Save/Load path, including Unicode path on Windows.
    QTemporaryDir profileDir;
    QVERIFY(profileDir.isValid());
    const QUrl profile=QUrl::fromLocalFile(profileDir.filePath(QStringLiteral("MIDI-\u00e9.json")));
    QVERIFY(studio.saveMidiProfileFile(profile));
    QFile saved(profile.toLocalFile());
    QVERIFY(saved.open(QIODevice::ReadOnly));
    const QByteArray serialized=saved.readAll();
    saved.close();
    QVERIFY(serialized.contains("mixer.crossfader"));
    studio.clearMidiMappings();
    QCOMPARE(studio.loadMidiProfileFile(profile),2);
    QCOMPARE(studio.midiMappings().size(),2);

    // Invalid input/unknown URI must not alter the active profile.
    const auto before=studio.exportMidiProfile();
    const QUrl invalid=QUrl::fromLocalFile(profileDir.filePath("invalid.json"));
    QFile malformed(invalid.toLocalFile());
    QVERIFY(malformed.open(QIODevice::WriteOnly));
    malformed.write("{\"name\":\"Do not apply\",\"mappings\":[{}]}");
    malformed.close();
    QCOMPARE(studio.loadMidiProfileFile(invalid),0);
    QCOMPARE(studio.exportMidiProfile(),before);
    QVERIFY(malformed.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QCOMPARE(malformed.write(QByteArray(1024*1024+1,' ')),qint64(1024*1024+1));
    malformed.close();
    QCOMPARE(studio.loadMidiProfileFile(invalid),0);
    QCOMPARE(studio.exportMidiProfile(),before);
    const QUrl remote("https://example.invalid/profile.json");
    const QUrl provider("content://example.invalid/document/42");
    QVERIFY(!studio.saveMidiProfileFile(remote));
    QCOMPARE(studio.loadMidiProfileFile(remote),0);
#ifndef Q_OS_ANDROID
    QVERIFY(!studio.saveMidiProfileFile(provider));
    QCOMPARE(studio.loadMidiProfileFile(provider),0);
#endif
    QVERIFY(!studio.saveMidiProfileFile(QUrl::fromLocalFile(profileDir.path())));
    QCOMPARE(studio.exportMidiProfile(),before);

    // Same manager and actual backend dispatch used when VCI-300 connects.
    studio.clearMidiMappings();
    QVERIFY(studio.midi_.installVestaxVci300BasicIfEmpty("VCI 300 DJ Controller"));
    QCOMPARE(studio.midiMappings().size(),40);
    studio.injectMidiMessage(0xB0,0x18,0,"VCI 300 DJ Controller");
    QVERIFY(std::abs(studio.value(0)) < 1e-3);
    studio.injectMidiMessage(0xB0,0x18,127,"Unrelated USB MIDI");
    QVERIFY(std::abs(studio.value(0)) < 1e-3);
    studio.injectMidiMessage(0xB0,0x18,127,"VCI 300 DJ Controller");
    QVERIFY(std::abs(studio.value(0)-1.) < 1e-3);

    // Exercise physical VCI-300 messages through the same Qt backend used
    // for WinMM, rather than mapping either half to the generic encoder.
    const auto originalRate=studio.state(0).value("speed").toDouble();
    studio.injectMidiMessage(0xb0,0x1c,0,"2- Vestax VCI-300");
    studio.injectMidiMessage(0xb0,0x3c,0,"2- Vestax VCI-300");
    studio.injectMidiMessage(0x90,0x53,127,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("scratching").toBool(),1000);
    studio.injectMidiMessage(0xb0,0x1c,0,"2- Vestax VCI-300");
    studio.injectMidiMessage(0xb0,0x3c,2,"2- Vestax VCI-300");
    QTest::qWait(70); // stationary held finger freezes rather than auto-releases
    QVERIFY(studio.state(0).value("scratching").toBool());
    studio.audioIo().beginDeckChange();
    const auto frozenVelocity=studio.audioEngine().deck(0).scratchVelocity;
    studio.audioIo().endDeckChange();
    QVERIFY(std::abs(frozenVelocity)<1e-6f);
    studio.injectMidiMessage(0x80,0x53,64,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("scratching").toBool(),1000);
    QVERIFY(studio.state(0).value("playing").toBool());
    QVERIFY(std::abs(studio.state(0).value("speed").toDouble()-originalRate)<.001);
    studio.injectMidiMessage(0xb0,0x1c,0,"2- Vestax VCI-300");
    studio.injectMidiMessage(0xb0,0x3c,4,"2- Vestax VCI-300"); // rim nudge
    QVERIFY(!studio.state(0).value("scratching").toBool());
    QVERIFY(std::abs(studio.state(0).value("speed").toDouble()-originalRate)<.001);
    studio.injectMidiMessage(0xb0,0x0d,0,"2- Vestax VCI-300");
    studio.injectMidiMessage(0xb0,0x2d,0,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("speed").toDouble()-.94)<.001,1000);
    studio.injectMidiMessage(0xb0,0x0d,64,"2- Vestax VCI-300");
    studio.injectMidiMessage(0xb0,0x2d,0,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("speed").toDouble()-1.0)<.001,1000);
    // Raw diagnostics, fine fader steps, and stage lock release a stationary
    // hold without changing either deck's rate or transport.
    const auto packetLog=studio.midiMonitorLog();
    QVERIFY(!packetLog.isEmpty());
    QVERIFY(packetLog.last().toMap().contains("hex"));
    QVERIFY(packetLog.last().toMap().contains("timestampMs"));
    studio.injectMidiMessage(0xb0,0x2d,96,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("speed").toDouble()>1.0005,1000);
    studio.injectMidiMessage(0xb0,0x2d,0,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("speed").toDouble()-1.0)<.001,1000);
    studio.injectMidiMessage(0xb0,0x19,64,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("cueMix").toDouble()-64./127.)<.01,1000);
    studio.injectMidiMessage(0xb0,0x0e,100,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("trim").toDouble()-200./127.)<.01,1000);
    const auto oldKey=studio.state(0).value("keyLock").toBool();
    studio.injectMidiMessage(0x90,0x26,127,"2- Vestax VCI-300");
    studio.injectMidiMessage(0x80,0x26,0,"2- Vestax VCI-300");
    QTRY_COMPARE_WITH_TIMEOUT(studio.state(0).value("keyLock").toBool(),!oldKey,1000);
    studio.injectMidiMessage(0x90,0x53,127,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("scratching").toBool(),1000);
    studio.setStageView(true);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("scratching").toBool(),1000);
    studio.setStageView(false);
    studio.injectMidiMessage(0x80,0x53,64,"2- Vestax VCI-300");
    studio.injectMidiMessage(0x90,0x54,127,"2- Vestax VCI-300");
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(1).value("scratching").toBool(),1000);
    studio.disconnectMidi(); // even a stationary top touch must release
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(1).value("scratching").toBool(),1000);
    // Native SX3 input is active without replacing the saved Vestax profile.
    const auto preservedVestax=studio.exportMidiProfile();
    const QString sx3=QStringLiteral("2- DDJ-SX3");
    studio.injectMidiMessage(0xb6,0x1f,64,sx3);
    studio.injectMidiMessage(0xb6,0x3f,0,sx3);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.value(0)-.5)<.001,1000);
    studio.injectMidiMessage(0xb0,0x00,127,sx3);
    studio.injectMidiMessage(0xb0,0x20,127,sx3);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("speed").toDouble()-1.08)<.001,1000);
    studio.injectMidiMessage(0xb0,0x00,64,sx3);
    studio.injectMidiMessage(0xb0,0x20,0,sx3);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(0).value("speed").toDouble()-1.)<.001,1000);
    // Real render-owned scratch on deck C and D, including deck-layer switch.
    for(int d=2;d<4;++d) {
      std::vector<float> samples(48000,.1f);
      studio.audioIo().beginDeckChange();
      studio.audioEngine().loadDeckBuffer(d,samples,samples,120.f);
      studio.audioIo().endDeckChange();
      studio.injectMidiMessage(0x90+d,0x36,127,sx3);
      QTRY_VERIFY_WITH_TIMEOUT(studio.state(d).value("scratching").toBool(),1000);
      studio.injectMidiMessage(0xb0+d,0x22,68,sx3);
      studio.injectMidiMessage(0x90+(d^2),0x72,127,sx3);
      QTRY_VERIFY_WITH_TIMEOUT(!studio.state(d).value("scratching").toBool(),1000);
      studio.injectMidiMessage(0x90+d,0x36,127,sx3);
      QTRY_VERIFY_WITH_TIMEOUT(studio.state(d).value("scratching").toBool(),1000);
      studio.disconnectMidi();
      QTRY_VERIFY_WITH_TIMEOUT(!studio.state(d).value("scratching").toBool(),1000);
      // Holding CUE across a physical layer change must release ownership,
      // even if no top-platter touch was made on that layer.
      studio.injectMidiMessage(0x90+d,0x0c,127,sx3);
      QTRY_VERIFY_WITH_TIMEOUT(studio.midiVciCueTokens_[d]!=0,1000);
      studio.injectMidiMessage(0x90+(d^2),0x72,127,sx3);
      QTRY_COMPARE_WITH_TIMEOUT(studio.midiVciCueTokens_[d],quint32(0),1000);
    }
    QCOMPARE(studio.exportMidiProfile(),preservedVestax);
    studio.clearMidiMappings();
    QCOMPARE(studio.importMidiProfile(before),2);
  }

  void testWaveBandEnergyDominance() {
    // Exact shared encoder: existing peak quantization, stereo energy at both
    // sample rates, not the spectral band of the loudest instantaneous sample.
    constexpr double pi=3.141592653589793;
    auto generate=[&](int rate,int i,int kind) {
      const double t=i/double(rate);
      float l=0,r=0;
      if(kind==0)l=r=float(.35*std::sin(2*pi*55*t));
      if(kind==1)l=r=float(.35*std::sin(2*pi*800*t));
      if(kind==2)l=r=float(.35*std::sin(2*pi*4200*t));
      if(kind==3)l=r=float(.32*std::sin(2*pi*55*t)+(i%(rate/100)==0?.65:0.));
      if(kind==4){l=float(.35*std::sin(2*pi*55*t));r=-l;}
      if(kind==5){l=float(.55*std::sin(2*pi*55*t));r=float(.20*std::sin(2*pi*4200*t));}
      if(kind==6){l=float(.20*std::sin(2*pi*55*t));r=float(.55*std::sin(2*pi*4200*t));}
      return std::array<float,2>{l,r};
    };
    const std::array<unsigned,7> expected{0,1,2,0,0,0,2};
    for(int rate:{12000,48000})for(int kind=0;kind<8;++kind) {
      djfila::WaveBandBin bin(rate);int correct=0,seen=0;
      for(int i=0;i<rate*2;++i) {
        const auto pcm=generate(rate,i,kind);bin.add(pcm[0],pcm[1]);
        if((i+1)%(rate/100)==0) {
          const unsigned code=bin.encoded();bin.clearBin();
          if(kind==7){QCOMPARE(code,0U);continue;}
          QVERIFY((code&15)>=7U);++seen;if((code>>4)==expected[kind])++correct;
        }
      }
      if(kind!=7)QVERIFY2(correct>=seen*9/10,"Per-bin stereo energy failed dominant frequency fixture");
    }
    QTemporaryDir dir;QVERIFY(dir.isValid());
    constexpr int rate=48000,frames=rate*2;
    const auto write=[&](int kind,int frameCount,const QString& name) {
      const QString path=dir.filePath(name);QFile f(path);
      if(!f.open(QIODevice::WriteOnly))return QString();
      QDataStream s(&f);s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF",4);s<<quint32(36+frameCount*4);s.writeRawData("WAVEfmt ",8);
      s<<quint32(16)<<quint16(1)<<quint16(2)<<quint32(rate)<<quint32(rate*4)<<quint16(4)<<quint16(16);
      s.writeRawData("data",4);s<<quint32(frameCount*4);
      QByteArray bytes(frameCount*4,0);
      for(int i=0;i<frameCount;++i){const auto v=generate(rate,i,kind);
        for(int c=0;c<2;++c)qToLittleEndian(qint16(std::lround(std::clamp(v[c],-1.f,1.f)*32767.f)),bytes.data()+4*i+2*c);}
      return f.write(bytes)==bytes.size()?path:QString();
    };
    auto assertWave=[&](const QString& wave,int kind) {
      QVERIFY(!wave.isEmpty());int correct=0,seen=0;
      for(auto c:wave){const unsigned code=unsigned(c.unicode()-48);
        if(kind==7){QCOMPARE(code,0U);continue;}
        if(code&15){++seen;if((code>>4)==expected[kind])++correct;}
      }
      if(kind!=7){QVERIFY(seen>0);QVERIFY(correct>=seen*9/10);}
    };
    std::atomic_bool cancel{false};
    for(int kind=0;kind<8;++kind) {
      const QString path=write(kind,frames,QStringLiteral("band-%1.wav").arg(kind));QVERIFY(!path.isEmpty());
      djfila::Media media(path);QVERIFY(media.prepare());assertWave(media.waveform(),kind);
      const auto full=djfila::Overview::compute(path,frames,cancel);
      QCOMPARE(full.detail.size(),qsizetype(frames/480));assertWave(full.detail,kind);
      QCOMPARE(full.coveredFrames,size_t(frames));
      QVERIFY(!full.small.isEmpty());
      QCOMPARE(djfila::Overview::compute(path,frames,cancel).detail,full.detail);
      // Overspecified coverage simulates premature EOF; never publish/save
      // a larger zero-filled overview under the same file key.
      const auto shortRead=djfila::Overview::compute(path,frames+48000,cancel);
      QVERIFY(shortRead.detail.isEmpty());QVERIFY(shortRead.small.isEmpty());
      QCOMPARE(djfila::Overview::compute(path,frames,cancel).detail,full.detail);
    }
    // Exercise actual Media::fill's length correction independently of the
    // backend's codec-specific duration/priming policy. The valid long WAV
    // decodes normally; only the synthetic declared metadata is overstated.
    const size_t actual=10*rate,declared=actual+960;
    const QString axisFixture=write(0,int(actual),QStringLiteral("axis-correction.wav"));
    QVERIFY(!axisFixture.isEmpty());
    djfila::Media axisMedia(axisFixture);QVERIFY(axisMedia.prepare());
    QCOMPARE(axisMedia.frames(),actual);
    // No streaming worker has started, so this friend-only setup cannot race.
    axisMedia.length.store(declared);
    axisMedia.waveFrameCount_=declared;
    axisMedia.wave=QString(qsizetype(declared/480),QChar(48));
    qInfo()<<"Deterministic Media EOF axis before"<<axisMedia.frames()<<axisMedia.waveFrameCount();
    QCOMPARE(axisMedia.fill(1),djfila::PlaybackAvailability::Ready);
    qInfo()<<"Deterministic Media EOF axis after"<<axisMedia.frames()<<axisMedia.waveFrameCount();
    QCOMPARE(axisMedia.frames(),actual);
    QCOMPARE(axisMedia.waveFrameCount(),declared);
    const auto correctedWave=axisMedia.waveform();
    QCOMPARE(correctedWave.size(),qsizetype(declared/480));
    QVERIFY(((correctedWave.at(qsizetype(djfila::Media::chunk/480+10)).unicode()-48)&15)>0);
    QCOMPARE(correctedWave.right(2),QStringLiteral("00"));
    // A bounded clean-EOF discrepancy is accepted, with absent tail markers,
    // coverage stored atomically and exact original coordinate on cache hits.
    const QString shortPadding=dir.filePath("band-0.wav");
    const auto padded=djfila::Overview::compute(shortPadding,frames+960,cancel);
    QCOMPARE(padded.coveredFrames,size_t(frames));
    QCOMPARE(padded.detail.size(),qsizetype((frames+960)/480));
    QCOMPARE(padded.detail.right(2),QStringLiteral("  "));
    // QML masks (char-48)&15; absent tail is zero energy while the string
    // retains its exact position through JSON/QString serialization.
    QCOMPARE((padded.detail.back().unicode()-48)&15,0);
    const auto serialized=QJsonDocument::fromVariant(QVariantMap{{"wave",padded.detail},{"smallWave",padded.small}}).toJson(QJsonDocument::Compact);
    const auto roundTrip=QJsonDocument::fromJson(serialized).toVariant().toMap();
    QCOMPARE(roundTrip.value("wave").toString(),padded.detail);
    QCOMPARE(roundTrip.value("smallWave").toString(),padded.small);
    const auto paddedReload=djfila::Overview::compute(shortPadding,frames+960,cancel);
    QCOMPARE(paddedReload.coveredFrames,padded.coveredFrames);
    QCOMPARE(paddedReload.detail,padded.detail);
    const auto exact=djfila::Overview::compute(shortPadding,frames,cancel);
    QCOMPARE(exact.coveredFrames,size_t(frames));QVERIFY(!exact.detail.contains(QChar(32)));
#ifndef Q_OS_ANDROID
    // Native media prepare reports compressed metadata duration, not always
    // actual decoded coverage (MP3 VBR/CBR priming, AAC padding).
    const auto ffmpeg=QStandardPaths::findExecutable("ffmpeg");
    QVERIFY(!ffmpeg.isEmpty());
    for(const auto& encoding: {QStringList{"cbr.mp3","-codec:a","libmp3lame","-b:a","128k"},
                               QStringList{"vbr.mp3","-codec:a","libmp3lame","-q:a","3"},
                               QStringList{"aac.m4a","-codec:a","aac","-b:a","128k"}}) {
      const QString path=dir.filePath(encoding.first());
      const auto args=QStringList{"-nostdin","-v","error","-y","-i",shortPadding}+encoding.mid(1)+QStringList{path};
      QCOMPARE(QProcess::execute(ffmpeg,args),0);
      djfila::Media source(path);QVERIFY(source.prepare());
      const auto requested=source.waveFrameCount();
      const auto corrected=source.frames();
      qInfo()<<"Compressed Media prepare"<<encoding.first()<<"declared"<<requested<<"decoded"<<corrected;
      QVERIFY(requested>0 && corrected>0);
      // Some decoder versions normalize duration up front; others preserve
      // or remove priming/padding. All must retain the original wave axis.
      const auto wave=djfila::Overview::compute(path,requested,cancel);
      qInfo()<<"Compressed waveform coverage"<<encoding.first()<<requested<<corrected<<wave.coveredFrames;
      QCOMPARE(source.waveFrameCount(),requested);
      QCOMPARE(source.waveform().size(),qsizetype(std::clamp<size_t>(requested/480,1,65536)));
      QVERIFY(!wave.detail.isEmpty());QVERIFY(wave.coveredFrames>0&&wave.coveredFrames<=requested);
      QVERIFY(requested-wave.coveredFrames<=4096);
      const auto reload=djfila::Overview::compute(path,requested,cancel);
      QCOMPARE(reload.coveredFrames,wave.coveredFrames);QCOMPARE(reload.detail,wave.detail);
      auto studio=std::make_unique<djfila::StudioBackend>();
      QSignalSpy loaded(studio.get(),&djfila::StudioBackend::loaded);
      QVERIFY(studio->openTrack(0,path));
      QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,15000);
      auto meta=studio->deckMediaMeta(0);
      QVERIFY(meta.value("waveFrameCount").toULongLong()>0);
      QTRY_VERIFY_WITH_TIMEOUT(!studio->deckMediaMeta(0).value("smallWave").toString().isEmpty(),15000);
      QCOMPARE(studio->deckMediaMeta(0).value("waveFrameCount").toULongLong(),studio->deckTransportState(0).value("count").toULongLong());
    }
#endif
    const QString cancelled=dir.filePath("cancelled.wav");
    QVERIFY(QFile::copy(dir.filePath("band-0.wav"),cancelled));
    cancel=true;
    const auto interrupted=djfila::Overview::compute(cancelled,frames,cancel);
    QVERIFY(interrupted.detail.isEmpty());QVERIFY(interrupted.cancelled);
    cancel=false;
    const auto failed=djfila::Overview::compute(dir.filePath("missing.wav"),frames,cancel);
    QVERIFY(failed.detail.isEmpty());QVERIFY(!failed.cancelled);
  }

  void testStereoAntiphaseWaveformAndCacheV3() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeStereoWav = [](const QString& path, int seconds, double freqHz, bool antiphase) -> bool {
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return false;
      const int rate = 48000;
      const int frames = seconds * rate;
      const quint32 dataBytes = static_cast<quint32>(frames * 4);
      QDataStream s(&f);
      s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF", 4);
      s << quint32(36 + dataBytes);
      s.writeRawData("WAVEfmt ", 8);
      s << quint32(16) << quint16(1) << quint16(2) << quint32(rate)
        << quint32(rate * 4) << quint16(4) << quint16(16);
      s.writeRawData("data", 4);
      s << dataBytes;
      QByteArray pcm(static_cast<qsizetype>(dataBytes), 0);
      for (int i = 0; i < frames; ++i) {
        const double l = 0.55 * std::sin(2.0 * 3.141592653589793 * freqHz * i / rate);
        const double r = antiphase ? -l : l;
        qToLittleEndian(static_cast<qint16>(std::lround(l * 32767.0)), pcm.data() + i * 4);
        qToLittleEndian(static_cast<qint16>(std::lround(r * 32767.0)), pcm.data() + i * 4 + 2);
      }
      const bool ok = f.write(pcm) == pcm.size();
      f.close();
      return ok;
    };

    const QString antiPath = dir.filePath(QStringLiteral("antiphase_stereo.wav"));
    const QString deckBPath = dir.filePath(QStringLiteral("deck_b_stereo.wav"));
    QVERIFY(writeStereoWav(antiPath, 3, 120.0, true));
    QVERIFY(writeStereoWav(deckBPath, 3, 220.0, false));

    const size_t frames = 3 * 48000;
    const size_t bins = std::clamp<size_t>(frames / 480, 1, 65536);

    // 1. Seed a stale silent wave-v1 cache entry for the exact same file key.
    QFileInfo fi(antiPath);
    const auto key = antiPath.toUtf8() + '\0' + QByteArray::number(fi.size()) + '-' +
                     QByteArray::number(fi.lastModified().toMSecsSinceEpoch());
    const auto hash = QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex();
    QDir v1Dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/wave-v1"));
    QVERIFY(v1Dir.mkpath(QStringLiteral(".")));
    {
      QFile stale(v1Dir.filePath(QString::fromLatin1(hash) + QStringLiteral(".peaks")));
      QVERIFY(stale.open(QIODevice::WriteOnly));
      QCOMPARE(stale.write(QByteArray(static_cast<qsizetype>(bins), '0')), static_cast<qint64>(bins));
      stale.close();
    }

    auto maxAmpOf = [](const QString& peaks) {
      int best = 0;
      for (QChar ch : peaks) best = std::max(best, (ch.unicode() - 48) & 15);
      return best;
    };

    // 2. Both old cache versions can contain peak-sample band labels.
    QDir v2Dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/wave-v2"));
    QVERIFY(v2Dir.mkpath(QStringLiteral(".")));
    {
      QFile stale(v2Dir.filePath(QString::fromLatin1(hash) + QStringLiteral(".peaks")));
      QVERIFY(stale.open(QIODevice::WriteOnly));
      QCOMPARE(stale.write(QByteArray(static_cast<qsizetype>(bins), '0')), static_cast<qint64>(bins));
    }
    std::atomic_bool cancel{false};
    // The shipped Windows bundle does not contain the ffmpeg executable.
    // Exercise that condition even on CI with FFmpeg installed globally.
#if defined(Q_OS_WIN) && defined(DJFILA_HAS_LIBAV)
    const auto previousPath=qgetenv("PATH");
    qputenv("PATH",QDir::toNativeSeparators(dir.path()).toUtf8());
    const auto overview = djfila::Overview::compute(antiPath, frames, cancel);
    qputenv("PATH",previousPath);
#else
    const auto overview = djfila::Overview::compute(antiPath, frames, cancel);
#endif
    QCOMPARE(overview.detail.size(), static_cast<qsizetype>(bins));
    QVERIFY(!overview.small.isEmpty());
    QVERIFY2(maxAmpOf(overview.detail) >= 8, "Anti-phase stereo overview collapsed to silence or read stale wave-v1 cache");
    QVERIFY2(maxAmpOf(overview.small) >= 8, "Anti-phase stereo smallWave collapsed to silence");

    QDir v3Dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/wave-v3"));
    QVERIFY(QFileInfo(v3Dir.filePath(QString::fromLatin1(hash) + QStringLiteral(".peaks"))).isFile());
    const auto cached = djfila::Overview::compute(antiPath, frames, cancel);
    QCOMPARE(cached.detail, overview.detail);
    QCOMPARE(cached.small, overview.small);

    // 3. Progressive Media::prepare() peaks must also preserve anti-phase stereo amplitude.
    djfila::Media media(antiPath);
    QVERIFY(media.prepare());
    QVERIFY2(maxAmpOf(media.waveform()) >= 8, "Progressive Media waveform collapsed on anti-phase stereo");

    // 4. Dual-deck streamed playback remains stable while portrait/landscape QML waveforms render.
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    QSignalSpy loaded(&studio, &djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0, antiPath));
    QVERIFY(studio.openTrack(1, deckBPath));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() >= 2, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value(QStringLiteral("smallWave")).toString().isEmpty() &&
                             !studio.state(1).value(QStringLiteral("smallWave")).toString().isEmpty(), 15000);
    QVERIFY(maxAmpOf(studio.state(0).value(QStringLiteral("wave")).toString()) >= 8);

    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
    QVERIFY(studio.state(1).value(QStringLiteral("playing")).toBool());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);

    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    const qint64 startA = studio.state(0).value(QStringLiteral("frame")).toLongLong();
    const qint64 startB = studio.state(1).value(QStringLiteral("frame")).toLongLong();
    int nonFinite = 0, silentBlocks = 0;
    for (int step = 0; step < 40; ++step) {
      if (step == 10) window->resize(390, 844);
      if (step == 25) window->resize(844, 390);
      const QByteArray block = io.read(256 * 2 * sizeof(float));
      QCOMPARE(block.size(), static_cast<qsizetype>(256 * 2 * sizeof(float)));
      const auto* samples = reinterpret_cast<const float*>(block.constData());
      float pk = 0.0f;
      for (int i = 0; i < 512; ++i) {
        if (!std::isfinite(samples[i])) ++nonFinite;
        pk = std::max(pk, std::abs(samples[i]));
      }
      if (pk < 1e-4f) ++silentBlocks;
      if (step % 5 == 0) QTest::qWait(20);
    }
    const qint64 endA = studio.state(0).value(QStringLiteral("frame")).toLongLong();
    const qint64 endB = studio.state(1).value(QStringLiteral("frame")).toLongLong();
    const qulonglong stalls = studio.diagnosticsMap().value(QStringLiteral("decoderStalls")).toULongLong();
    io.setRealtimeActive(false);
    io.stopStream();
    QCOMPARE(nonFinite, 0);
    QCOMPARE(silentBlocks, 0);
    QCOMPARE(stalls, 0ULL);
    QVERIFY(endA > startA + 4096);
    QVERIFY(endB > startB + 4096);
    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings during dual-deck streamed waveform rendering");
  }

  void testHubTempoTouchWhileStreaming() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Real, long-enough PCM WAV fixtures exercise progressive media rather
    // than a preloaded demo buffer. No copyrighted music or actual device needed.
    auto writeWave = [](const QString& path, double frequency) {
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return false;
      constexpr int rate = 48000, seconds = 45, frames = rate * seconds;
      constexpr quint32 bytes = frames * 4;
      QDataStream s(&f);
      s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF", 4);
      s << quint32(36 + bytes);
      s.writeRawData("WAVEfmt ", 8);
      s << quint32(16) << quint16(1) << quint16(2) << quint32(rate)
        << quint32(rate * 4) << quint16(4) << quint16(16);
      s.writeRawData("data", 4);
      s << bytes;
      QByteArray pcm(bytes, 0);
      for (int i = 0; i < frames; ++i) {
        const qint16 sample = static_cast<qint16>(std::lround(12000 * std::sin(
            6.283185307179586 * frequency * i / rate)));
        qToLittleEndian(sample, pcm.data() + i * 4);
        qToLittleEndian(sample, pcm.data() + i * 4 + 2);
      }
      return f.write(pcm) == pcm.size();
    };
    const auto a = dir.filePath("tempo_a.wav"), b = dir.filePath("tempo_b.wav");
    QVERIFY(writeWave(a, 110.0));
    QVERIFY(writeWave(b, 183.0));
    auto storage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *storage;
    QSignalSpy loaded(&studio, &djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0, a));
    QVERIFY(studio.openTrack(1, b));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() >= 2, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.state(0).value("smallWave").toString().isEmpty() &&
                             !studio.state(1).value("smallWave").toString().isEmpty(), 15000);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath("AppRoot.qml")));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    auto findVisual = [](auto&& self, QQuickItem* item, const QString& name) -> QQuickItem* {
      if (!item) return nullptr;
      if (item->objectName() == name) return item;
      for (auto* child : item->childItems())
        if (auto* found = self(self, child, name)) return found;
      return nullptr;
    };
    auto findItem = [&](const QString& name) { return findVisual(findVisual, window->contentItem(), name); };
    auto* live = findItem("phantomOriginalLive");
    auto* hubButton = findItem("phantomMixerHubButton");
    auto* wave = findItem("phantomWaveA");
    QVERIFY(live && hubButton && wave);
    QVERIFY(live->setProperty("touchMixer", true));
    window->resize(390, 844);
    QTest::qWait(1100);
    auto* touch = QTest::createTouchDevice();
    auto tap = [&](QQuickItem* item) {
      const auto p = item->mapToScene(item->boundingRect().center()).toPoint();
      QTest::touchEvent(window, touch).press(0, p, window);
      QTest::touchEvent(window, touch).release(0, p, window);
    };
    tap(hubButton);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("hubOpen").toBool(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(findItem("phantomTempoA") != nullptr, 1500);
    QVERIFY(!wave->isVisible()); // Opaque mobile hub must not draw the covered detail wave.

    // Seek near a progressive Media chunk boundary before starting the render owner.
    for (int d : {0, 1}) studio.perform({{"id",d},{"op","seek"},{"value",7.5 / 45.0}});
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value("frame").toLongLong() > 7 * 48000 &&
                             studio.state(1).value("frame").toLongLong() > 7 * 48000, 1500);
    QTest::qWait(200);
    studio.perform({{"id",0},{"op","play"},{"value",1}});
    studio.perform({{"id",1},{"op","play"},{"value",1}});
    QVERIFY(studio.state(0).value("playing").toBool() && studio.state(1).value("playing").toBool());
    auto& io = studio.audioIo();
    io.startStream(256, 2, 48000, djfila::DevicePcm::Int16, 2048);
    io.setRealtimeActive(true);
    struct StreamGuard {
      djfila::EngineAudioIoDevice& io;
      ~StreamGuard() { io.setRealtimeActive(false); io.stopStream(); }
    } streamGuard{io};
    std::atomic<int> validBlocks{0}, shortBlocks{0}, silentBlocks{0};
    std::jthread audio([&](std::stop_token stop) {
      QByteArray block(2048 * 2 * sizeof(qint16), 0);
      while (!stop.stop_requested()) {
        if (io.pullTransport(block.data(), block.size()) == block.size()) {
          int peak = 0;
          for (int j = 0; j < 4096; ++j) {
            const int sample = qFromLittleEndian<qint16>(block.constData() + j * 2);
            peak = std::max(peak, std::abs(sample));
          }
          if (peak < 4) ++silentBlocks;
          ++validBlocks;
        } else ++shortBlocks;
        std::this_thread::sleep_for(std::chrono::milliseconds(42));
      }
    });
    const auto startA = studio.state(0).value("frame").toLongLong();
    const auto startB = studio.state(1).value("frame").toLongLong();
    const auto rejectsBefore = studio.diagnosticsMap().value("controlQueueRejected").toULongLong();
    for (const QSize size : {QSize(390,844), QSize(844,390)}) {
      window->resize(size);
      QTest::qWait(120);
      const bool portrait = size.height() > size.width();
      // Vertical swipe beginning on the fader itself must scroll without
      // changing its value. Release and return to the top for horizontal tests.
      auto* scroll = findItem("phantomTouchMixerScroll");
      auto* scrollFader = findItem(portrait ? "phantomTempoB" : "phantomTempoA");
      if (portrait) {
        auto* tab = findItem("phantomMixerDeckB");
        QVERIFY(tab && tab->isVisible());
        tap(tab);
      }
      QVERIFY(scroll && scrollFader && scrollFader->isVisible());
      const int scrollDeck = portrait ? 1 : 0;
      const double previousRate = studio.state(scrollDeck).value("speed").toDouble();
      const QPoint swipeStart = scrollFader->mapToScene(scrollFader->boundingRect().center()).toPoint();
      QTest::touchEvent(window, touch).press(0, swipeStart, window);
      for (int n = 1; n <= 10; ++n) {
        QTest::touchEvent(window, touch).move(0, swipeStart - QPoint(0, n * 9), window);
        QTest::qWait(10);
      }
      QTest::touchEvent(window, touch).release(0, swipeStart - QPoint(0,90), window);
      QTRY_VERIFY_WITH_TIMEOUT(scroll->property("contentY").toDouble() > 15.0, 1500);
      QVERIFY(std::abs(studio.state(scrollDeck).value("speed").toDouble() - previousRate) < 0.015);
      QVERIFY(QMetaObject::invokeMethod(scroll, "cancelFlick"));
      scroll->setProperty("contentY", 0);
      QTest::qWait(100);
      for (int lockDeck : {-1, 0, 1}) {
        for (int d : {0, 1})
          studio.perform({{"id",d},{"op","keyLock"},{"value",d == lockDeck ? 1 : 0}});
        for (int d : {0, 1}) {
          const QString name = d == 0 ? "phantomTempoA" : "phantomTempoB";
          if (portrait) {
            auto* tab = findItem(d == 0 ? "phantomMixerDeckA" : "phantomMixerDeckB");
            QVERIFY(tab && tab->isVisible());
            tap(tab);
          }
          auto* fader = findItem(name);
          QVERIFY(fader);
          QTRY_VERIFY_WITH_TIMEOUT(fader->isVisible() && fader->isEnabled(), 1500);
          const auto scene = fader->mapRectToScene(fader->boundingRect());
          QVERIFY(QRectF(QPointF{}, QSizeF(size)).adjusted(-1,-1,1,1).contains(scene));
          auto at = [&](double target) {
            const double x = 11.0 + (fader->width() - 22.0) * (target - 0.5) / 1.5;
            return fader->mapToScene(QPointF(x, fader->height() - 16)).toPoint();
          };
          QTest::touchEvent(window, touch).press(0, at(0.5), window);
          QTest::touchEvent(window, touch).release(0, at(0.5), window);
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(d).value("speed").toDouble() - 0.5) < 0.025, 2000);
          QTest::touchEvent(window, touch).press(0, at(0.5), window);
          for (int n = 0; n <= 40; ++n) {
            QTest::touchEvent(window, touch).move(0, at(0.5 + 1.5 * n / 40.0), window);
            QTest::qWait(8);
          }
          for (int n = 0; n <= 20; ++n) {
            QTest::touchEvent(window, touch).move(0, at(2.0 - 0.75 * n / 20.0), window);
            QTest::qWait(8);
          }
          QTest::touchEvent(window, touch).release(0, at(1.25), window);
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(studio.state(d).value("speed").toDouble() - 1.25) < 0.025, 2000);
          QTRY_VERIFY_WITH_TIMEOUT(std::abs(fader->property("shown").toDouble() - 1.25) < 0.025, 2000);
          QTRY_VERIFY_WITH_TIMEOUT(!fader->property("awaiting").toBool(), 1000);
          QVERIFY(!fader->property("dragging").toBool());
          QVERIFY(studio.state(0).value("playing").toBool() && studio.state(1).value("playing").toBool());
        }
      }
    }
    // Rotate while touching: old coordinates must not enqueue further tempo
    // changes after cancellation. Closing re-enables detailed waveform painting.
    auto* fader = findItem("phantomTempoA");
    QVERIFY(fader && fader->isVisible());
    const QPoint point = fader->mapToScene(fader->boundingRect().center()).toPoint();
    QTest::touchEvent(window, touch).press(0, point, window);
    QTest::touchEvent(window, touch).move(0, point + QPoint(30,0), window);
    QTRY_VERIFY_WITH_TIMEOUT(fader->property("dragging").toBool(), 500);
    window->resize(390,844);
    QTRY_VERIFY_WITH_TIMEOUT(!fader->property("dragging").toBool(), 500);
    QTest::touchEvent(window, touch).release(0, point, window);
    tap(hubButton);
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("hubOpen").toBool() && wave->isVisible(), 1500);
    audio.request_stop();
    audio.join();
    QVERIFY(validBlocks.load() > 40);
    QCOMPARE(shortBlocks.load(), 0);
    QVERIFY(silentBlocks.load() < validBlocks.load() / 10);
    QCOMPARE(studio.diagnosticsMap().value("controlQueueRejected").toULongLong(), rejectsBefore);
    QVERIFY(studio.state(0).value("frame").toLongLong() > startA + 4096);
    QVERIFY(studio.state(1).value("frame").toLongLong() > startB + 4096);
    for (const auto& w : warnings) qWarning() << "QML warning:" << w.toString();
    QVERIFY2(warnings.isEmpty(), "Mobile hub must not generate QML warnings");
  }

  void testUiStabilityStressRotationReloadDialogs() {
    // Deterministic stress test reproducing P0 UI/lifecycle crash surfaces:
    // two decks playing while rapidly rotating with changing insets, rapidly replacing tracks
    // (including superseded async loads), searching/scrolling libraries, switching across all
    // workspaces, opening/closing dialogs/drawers/popups/hub, triggering Back navigation, and
    // hiding/showing the window before clean teardown.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    auto writeToneWav = [&](const QString& name, double freqHz) {
      const QString path = temp.filePath(name);
      const uint32_t sampleRate = 48000;
      // Keep the source alive throughout UI animations and CI scheduler delays.
      // A 4s fixture could reach natural EOF before the hide/show assertion.
      const uint32_t frames = sampleRate * 45;
      const uint32_t dataBytes = frames * 4;
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return QString();
      auto u16 = [&](uint16_t v) {
        char b[2] = {char(v & 0xff), char((v >> 8) & 0xff)};
        f.write(b, 2);
      };
      auto u32 = [&](uint32_t v) {
        char b[4] = {char(v & 0xff), char((v >> 8) & 0xff), char((v >> 16) & 0xff), char((v >> 24) & 0xff)};
        f.write(b, 4);
      };
      f.write("RIFF", 4); u32(36 + dataBytes); f.write("WAVEfmt ", 8);
      u32(16); u16(1); u16(2); u32(sampleRate); u32(sampleRate * 4); u16(4); u16(16);
      f.write("data", 4); u32(dataBytes);
      QByteArray pcm;
      pcm.resize(static_cast<qsizetype>(dataBytes));
      auto* dst = reinterpret_cast<int16_t*>(pcm.data());
      for (uint32_t i = 0; i < frames; ++i) {
        const double t = double(i) / double(sampleRate);
        const int16_t s = static_cast<int16_t>(std::lround(std::sin(2.0 * 3.14159265358979323846 * freqHz * t) * 18000.0));
        dst[2 * i] = s;
        dst[2 * i + 1] = s;
      }
      if (f.write(pcm) != pcm.size()) return QString();
      f.close();
      return path;
    };

    const QString trackA1 = writeToneWav(QStringLiteral("Alpha_House_124.wav"), 220.0);
    const QString trackA2 = writeToneWav(QStringLiteral("Beta_Techno_128.wav"), 277.18);
    const QString trackB1 = writeToneWav(QStringLiteral("Gamma_Groove_124.wav"), 329.63);
    const QString trackB2 = writeToneWav(QStringLiteral("Delta_Break_126.wav"), 440.0);
    QVERIFY(!trackA1.isEmpty() && !trackA2.isEmpty() && !trackB1.isEmpty() && !trackB2.isEmpty());

    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    // Negative plugin slot indices must fail cleanly without unsigned wrap-around.
    QVERIFY(!studio.micMovePlugin(0, -1, 0));
    QVERIFY(!studio.micMovePlugin(0, 0, -1));
    QVERIFY(!studio.micRemovePlugin(0, -1));
    studio.micSetPluginBypass(0, -1, true);

    QSignalSpy loadedSpy(&studio, &djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0, trackA1));
    QVERIFY(studio.openTrack(1, trackB1));
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() >= 2, 15000);
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
    QVERIFY(studio.state(1).value(QStringLiteral("playing")).toBool());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };
    auto* live = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOriginalLive"));
    auto* studioMenu = window->findChild<QObject*>(QStringLiteral("phantomStudioMenu"));
    auto* libraryDrawer = window->findChild<QObject*>(QStringLiteral("phantomLibraryDrawer"));
    auto* midiDrawer = window->findChild<QObject*>(QStringLiteral("phantomMidiDrawer"));
    auto* aboutDialog = window->findChild<QObject*>(QStringLiteral("phantomAboutDialog"));
    auto* aboutBuild = window->findChild<QObject*>(QStringLiteral("phantomAboutBuildIdentity"));
    QVERIFY(aboutBuild);
    QVERIFY(aboutBuild->property("text").toString().contains(studio.buildIdentity()));
    QVERIFY(aboutBuild->property("text").toString().contains(QString::number(studio.buildNumber())));
    QVERIFY(studio.buildIdentity().startsWith(studio.version()+QStringLiteral("+")));
    auto* expandedPlatter = window->findChild<QObject*>(QStringLiteral("phantomExpandedPlatter"));
    auto* liveLibraryPopup = window->findChild<QObject*>(QStringLiteral("phantomLiveLibraryPopup"));
    QVERIFY(live && studioMenu && libraryDrawer && midiDrawer && aboutDialog && expandedPlatter && liveLibraryPopup);

    // Continuous realtime audio-pull thread running throughout the entire UI stress sequence.
    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    std::atomic<bool> stopAudio{false};
    std::atomic<int> blocksPulled{0};
    std::atomic<int> nonFinite{0};
    std::thread audioPull([&] {
      while (!stopAudio.load(std::memory_order_relaxed)) {
        const QByteArray blk = io.read(256 * 2 * sizeof(float));
        if (blk.size() == static_cast<qsizetype>(256 * 2 * sizeof(float))) {
          const auto* f = reinterpret_cast<const float*>(blk.constData());
          for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(f[i])) ++nonFinite;
          }
          ++blocksPulled;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    // Always stop the render owner before the backend on assertion failure.
    struct PullGuard {
      djfila::EngineAudioIoDevice& io;
      std::atomic<bool>& stop;
      std::thread& worker;
      bool done = false;
      void finish() {
        if (done) return;
        done = true;
        stop.store(true, std::memory_order_relaxed);
        if (worker.joinable()) worker.join();
        io.setRealtimeActive(false);
        io.stopStream();
      }
      ~PullGuard() { finish(); }
    } pullGuard{io, stopAudio, audioPull};

    // 1. Rapid portrait/landscape/short-wide rotations with changing insets while both decks play.
    const QList<QSize> sizes = {
      QSize(390, 844), QSize(844, 390), QSize(360, 640), QSize(920, 420), QSize(1200, 780),
      QSize(390, 844), QSize(844, 390), QSize(1200, 780)
    };
    const QList<QVariantMap> insetsList = {
      {{"top", 38}, {"bottom", 24}, {"left", 0}, {"right", 0}},
      {{"top", 0}, {"bottom", 20}, {"left", 42}, {"right", 24}},
      {{"top", 28}, {"bottom", 18}, {"left", 0}, {"right", 0}},
      {{"top", 0}, {"bottom", 0}, {"left", 0}, {"right", 0}}
    };
    for (int i = 0; i < sizes.size(); ++i) {
      window->setProperty("platformInsets", insetsList[i % insetsList.size()]);
      window->resize(sizes[i]);
      live->setProperty("zoom", (i % 4) == 0 ? 1 : (1 << (i % 4)));
      QTest::qWait(35);
    }
    window->setProperty("platformInsets", QVariantMap{{"top", 0}, {"bottom", 0}, {"left", 0}, {"right", 0}});
    live->setProperty("zoom", 1);

    // 2. Rapid superseded track replacements on Deck A while Deck B keeps playing, then Deck B while A plays.
    const int beforeReloads = loadedSpy.count();
    QVERIFY(studio.openTrack(0, trackA2));
    QVERIFY(studio.openTrack(0, trackA1));
    QVERIFY(studio.openTrack(0, trackA2)); // Supersedes earlier queued loads via atomic generation_[0]
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() > beforeReloads, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value(QStringLiteral("name")).toString().contains(QStringLiteral("Beta_Techno")), 15000);
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value(QStringLiteral("playing")).toBool() &&
                             studio.state(1).value(QStringLiteral("playing")).toBool(), 1500);

    const int beforeReloadB = loadedSpy.count();
    QVERIFY(studio.openTrack(1, trackB2));
    QVERIFY(studio.openTrack(1, trackB1));
    QVERIFY(studio.openTrack(1, trackB2));
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() > beforeReloadB, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(1).value(QStringLiteral("name")).toString().contains(QStringLiteral("Delta_Break")), 15000);
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QTRY_VERIFY_WITH_TIMEOUT(studio.state(0).value(QStringLiteral("playing")).toBool() &&
                             studio.state(1).value(QStringLiteral("playing")).toBool(), 1500);

    // 3. Rapid workspace switching (0..8) with live playback and rotation.
    for (int ws : {1, 2, 3, 4, 5, 6, 7, 8, 0, 5, 6, 8, 0}) {
      window->setProperty("activeWorkspace", ws);
      if (ws == 6 || ws == 8) window->resize(ws == 6 ? QSize(390, 844) : QSize(1200, 780));
      QTest::qWait(35);
    }
    QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
    QVERIFY(studio.state(1).value(QStringLiteral("playing")).toBool());

    // 4. Rapid search & scroll churn in Library drawer and docked PrepareLibrary.
    window->resize(1200, 780);
    window->setProperty("activeWorkspace", 0);
    window->setProperty("desktopLibraryOpen", true);
    QTest::qWait(60);
    auto* prepareTracks = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPrepareTracks"));
    auto* prepareSearch = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPrepareSearch"));
    QVERIFY(prepareTracks && prepareSearch);
    for (const QString& q : {QStringLiteral("Beta"), QStringLiteral("124"), QStringLiteral("Delta"), QStringLiteral("zzz_nomatch"), QString()}) {
      prepareSearch->setProperty("text", q);
      QTest::qWait(20);
      prepareTracks->setProperty("contentY", q.isEmpty() ? 0.0 : 24.0);
    }
    for (int iter = 0; iter < 4; ++iter) {
      QVERIFY(QMetaObject::invokeMethod(libraryDrawer, "open"));
      QTRY_VERIFY_WITH_TIMEOUT(libraryDrawer->property("opened").toBool(), 1500);
      QTest::qWait(25);
      QVERIFY(QMetaObject::invokeMethod(libraryDrawer, "close"));
      QTRY_VERIFY_WITH_TIMEOUT(!libraryDrawer->property("visible").toBool(), 1500);
    }
    window->setProperty("desktopLibraryOpen", false);

    // 5. Repeated dialog/popup/hub open/close churn + deterministic Back navigation dismissal.
    for (int round = 0; round < 3; ++round) {
      live->setProperty("hubOpen", true);
      live->setProperty("big", round % 2);
      QVERIFY(QMetaObject::invokeMethod(expandedPlatter, "open"));
      QVERIFY(QMetaObject::invokeMethod(liveLibraryPopup, "open"));
      QVERIFY(QMetaObject::invokeMethod(studioMenu, "open"));
      QVERIFY(QMetaObject::invokeMethod(midiDrawer, "open"));
      QVERIFY(QMetaObject::invokeMethod(aboutDialog, "open"));
      QTRY_VERIFY_WITH_TIMEOUT(midiDrawer->property("opened").toBool(), 1500);
      QTest::qWait(20);

      // Dismiss stack in order via AppRoot.handleBackNavigation().
      bool handled = false;
      int steps = 0;
      do {
        QVariant ret;
        QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, ret)));
        handled = ret.toBool();
        if (handled) {
          ++steps;
          if (!midiDrawer->property("opened").toBool() && midiDrawer->property("visible").toBool()) {
            QTRY_VERIFY_WITH_TIMEOUT(!midiDrawer->property("visible").toBool(), 1500);
          }
          QTest::qWait(15);
        }
      } while (handled && steps < 12);
      QVERIFY(!handled);
      QVERIFY(steps >= 6 && steps <= 8);
      QVERIFY(!aboutDialog->property("visible").toBool());
      QVERIFY(!studioMenu->property("visible").toBool());
      QVERIFY(!midiDrawer->property("visible").toBool());
      QVERIFY(!liveLibraryPopup->property("visible").toBool());
      QVERIFY(!expandedPlatter->property("visible").toBool());
      QVERIFY(!live->property("hubOpen").toBool());
    }

    // Back from non-DJ workspace returns cleanly to workspace 0.
    window->setProperty("activeWorkspace", 5);
    QTest::qWait(40);
    QVariant backFromWs;
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backFromWs)));
    QVERIFY(backFromWs.toBool());
    QCOMPARE(window->property("activeWorkspace").toInt(), 0);

    // 6. Window hide/show lifecycle while audio continues playing. Assert
    // preconditions independently, then advancement in BOTH phases.
    auto frameNow = [&](int d) { return studio.state(d).value(QStringLiteral("frame")).toLongLong(); };
    auto playingNow = [&](int d) { return studio.state(d).value(QStringLiteral("playing")).toBool(); };
    auto hasHeadroom = [&](int d) {
      const auto s = studio.state(d);
      return s.value(QStringLiteral("count")).toLongLong() - s.value(QStringLiteral("frame")).toLongLong()
          > 2 * s.value(QStringLiteral("rate")).toLongLong();
    };
    auto transportSummary = [&] {
      QStringList fields;
      for (int d : {0, 1}) {
        const auto s = studio.state(d);
        fields << QStringLiteral("%1 frame=%2/%3 playing=%4 buffering=%5 decodeFailed=%6")
            .arg(d).arg(s.value("frame").toLongLong()).arg(s.value("count").toLongLong())
            .arg(s.value("playing").toBool()).arg(s.value("buffering").toBool())
            .arg(s.value("decodeFailed").toBool());
      }
      return fields.join(QStringLiteral("; "));
    };
    qInfo().noquote() << "UI lifecycle before hide:" << transportSummary();
    QVERIFY2(playingNow(0) && playingNow(1), qPrintable(transportSummary()));
    QVERIFY2(hasHeadroom(0) && hasHeadroom(1), qPrintable(transportSummary()));
    const qint64 frameBeforeA = frameNow(0), frameBeforeB = frameNow(1);
    QTRY_VERIFY_WITH_TIMEOUT(frameNow(0) > frameBeforeA && frameNow(1) > frameBeforeB, 1500);
    const qint64 frameA0 = frameNow(0), frameB0 = frameNow(1);

    window->hide();
    QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 500);
    QTRY_VERIFY_WITH_TIMEOUT(playingNow(0) && playingNow(1) &&
                             frameNow(0) > frameA0 && frameNow(1) > frameB0, 1500);
    const qint64 hiddenA = frameNow(0), hiddenB = frameNow(1);
    qInfo().noquote() << "UI lifecycle while hidden:" << transportSummary();

    window->show();
    QTRY_VERIFY_WITH_TIMEOUT(window->isVisible(), 500);
    QTRY_VERIFY_WITH_TIMEOUT(playingNow(0) && playingNow(1) &&
                             frameNow(0) > hiddenA && frameNow(1) > hiddenB, 1500);
    const qint64 frameA1 = frameNow(0), frameB1 = frameNow(1);
    qInfo().noquote() << "UI lifecycle after show:" << transportSummary();
    pullGuard.finish();

    QVERIFY(blocksPulled.load() > 20);
    QCOMPARE(nonFinite.load(), 0);
    QVERIFY(frameA1 > frameA0);
    QVERIFY(frameB1 > frameB0);
    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings during UI crash & stability stress test");
  }

  void testThemeSystemLiveSwitchAndPersistence() {
    QVERIFY(QFile::exists(QStringLiteral(":/phantom/themes/PhantomTheme.qml")));

    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    // Start from default Spectre theme cleanly.
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));
    QVERIFY(studio.loadDemoTracks());

    // Configure non-default tempos on both decks, a MIDI mapping, and a Phantom Link host session
    // to prove theme switching never reloads tracks, resets transport/tempo, or disturbs MIDI/Link.
    studio.perform({{"id", 0}, {"op", "tempo"}, {"value", 1.06}});
    studio.perform({{"id", 1}, {"op", "tempo"}, {"value", 0.97}});
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
    QVERIFY(studio.state(1).value(QStringLiteral("playing")).toBool());

    studio.clearMidiMappings();
    studio.startMidiLearn(QStringLiteral("mixer.crossfader"), QStringLiteral("fader"));
    studio.injectMidiMessage(0xB0, 12, 64, QStringLiteral("theme-test-midi"));
    QTest::qWait(20);
    QCOMPARE(studio.midiMappings().size(), 1);

    studio.linkStartHost(1, QStringLiteral("ThemeTestBooth"), 0, false);
    QTRY_COMPARE_WITH_TIMEOUT(studio.linkState().value(QStringLiteral("role")).toString(),
                              QStringLiteral("host"), 3000);
    const QString initialLinkRole = studio.linkState().value(QStringLiteral("role")).toString();
    const bool linkStarted = (initialLinkRole == QStringLiteral("host"));
    struct LinkCleanup {
      djfila::StudioBackend& s;
      bool active;
      ~LinkCleanup() {
        if (active) s.linkStopSession();
        s.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));
      }
    } linkCleanup{studio, linkStarted};

    QSignalSpy loadedSpy(&studio, &djfila::StudioBackend::loaded);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load in theme test");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };
    auto* live = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOriginalLive"));
    auto* waveA = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomWaveA"));
    auto* phaseSeam = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPhaseSeam"));
    auto* settingsDialog = window->findChild<QObject*>(QStringLiteral("phantomSettingsDialog"));
    QObject* themeObj = window->property("theme").value<QObject*>();
    QVERIFY(live && waveA && phaseSeam && settingsDialog && themeObj);

    QCOMPARE(window->property("activeThemeId").toString(), QStringLiteral("spectre"));
    QVERIFY(QMetaObject::invokeMethod(settingsDialog, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(settingsDialog->property("visible").toBool(), 1000);

    // All 5 theme cards must be instantiated in Settings.
    const QStringList allThemes = {
      QStringLiteral("spectre"),
      QStringLiteral("club_classic"),
      QStringLiteral("ice"),
      QStringLiteral("ember"),
      QStringLiteral("mono")
    };
    for (const QString& tid : allThemes) {
      const QString cardName = QStringLiteral("phantomThemeCard_") + tid;
      QObject* card = findVisual(findVisual, window->contentItem(), cardName);
      if (!card) card = window->findChild<QObject*>(cardName);
      QVERIFY2(card != nullptr, qPrintable(QStringLiteral("Missing theme card: ") + tid));
    }

    // Back navigation must close Settings dialog cleanly.
    QVariant backRet;
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QVERIFY(backRet.toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!settingsDialog->property("visible").toBool(), 1000);

    // Start live dual-deck audio pull while cycling all 5 themes across desktop + phone layouts.
    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    std::atomic<bool> stopAudio{false};
    std::atomic<int> blocksPulled{0};
    std::atomic<int> nonFinite{0};
    std::atomic<int> silentBlocks{0};
    std::thread audioPull([&] {
      while (!stopAudio.load(std::memory_order_relaxed)) {
        const QByteArray blk = io.read(256 * 2 * sizeof(float));
        if (blk.size() == static_cast<qsizetype>(256 * 2 * sizeof(float))) {
          const auto* f = reinterpret_cast<const float*>(blk.constData());
          float pk = 0.0f;
          for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(f[i])) ++nonFinite;
            pk = std::max(pk, std::abs(f[i]));
          }
          if (pk < 1e-4f) ++silentBlocks;
          ++blocksPulled;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    struct PullGuard {
      djfila::EngineAudioIoDevice& io;
      std::atomic<bool>& stop;
      std::thread& worker;
      bool done = false;
      void finish() {
        if (done) return;
        done = true;
        stop.store(true, std::memory_order_relaxed);
        if (worker.joinable()) worker.join();
        io.setRealtimeActive(false);
        io.stopStream();
      }
      ~PullGuard() { finish(); }
    } pullGuard{io, stopAudio, audioPull};

    const qint64 initialFrameA = studio.state(0).value(QStringLiteral("frame")).toLongLong();
    const qint64 initialFrameB = studio.state(1).value(QStringLiteral("frame")).toLongLong();
    const QList<QSize> layouts = {
      QSize(1200, 780),
      QSize(390, 844),
      QSize(844, 390),
      QSize(1200, 780)
    };
    const QStringList switchOrder = {
      QStringLiteral("club_classic"),
      QStringLiteral("ice"),
      QStringLiteral("ember"),
      QStringLiteral("mono"),
      QStringLiteral("spectre"),
      QStringLiteral("ember")
    };

    for (int i = 0; i < switchOrder.size(); ++i) {
      const QString& tid = switchOrder[i];
      window->resize(layouts[i % layouts.size()]);
      live->setProperty("touchMixer", (i % 2) == 1);
      live->setProperty("hubOpen", (i % 3) == 1);
      QVERIFY(QMetaObject::invokeMethod(window, "setTheme", Q_ARG(QVariant, tid)));
      QTest::qWait(45);

      QCOMPARE(window->property("activeThemeId").toString(), tid);
      QCOMPARE(studio.screenValue(QStringLiteral("theme"), QStringLiteral("spectre")).toString(), tid);
      QVERIFY(waveA->property("paintKey").toString().endsWith(QStringLiteral("|") + tid));
      QVERIFY(phaseSeam->property("paintKey").toString().endsWith(QStringLiteral("|") + tid));
      // Red clipping indicator MUST remain invariant across all 5 themes.
      QCOMPARE(themeObj->property("meterClip").value<QColor>(), QColor(QStringLiteral("#EF4444")));
      QCOMPARE(themeObj->property("danger").value<QColor>(), QColor(QStringLiteral("#EF4444")));
      // Zero track reloads, zero transport resets, unchanged tempo, preserved MIDI & Link.
      QCOMPARE(loadedSpy.count(), 0);
      QVERIFY(studio.state(0).value(QStringLiteral("playing")).toBool());
      QVERIFY(studio.state(1).value(QStringLiteral("playing")).toBool());
      QVERIFY(std::abs(studio.state(0).value(QStringLiteral("speed")).toDouble() - 1.06) < 1e-3);
      QVERIFY(std::abs(studio.state(1).value(QStringLiteral("speed")).toDouble() - 0.97) < 1e-3);
      QCOMPARE(studio.midiMappings().size(), 1);
      QCOMPARE(studio.linkState().value(QStringLiteral("role")).toString(), initialLinkRole);
    }

    live->setProperty("hubOpen", false);
    QTest::qWait(40);
    pullGuard.finish();

    QVERIFY(blocksPulled.load() > 15);
    QCOMPARE(nonFinite.load(), 0);
    QCOMPARE(silentBlocks.load(), 0);
    QVERIFY(studio.state(0).value(QStringLiteral("frame")).toLongLong() > initialFrameA + 2048);
    QVERIFY(studio.state(1).value(QStringLiteral("frame")).toLongLong() > initialFrameB + 2048);

    // Offline persistence across relaunch: "ember" was last selected above.
    {
      QQmlApplicationEngine reloadEngine;
      reloadEngine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
      reloadEngine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
      connect(&reloadEngine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
        warnings.append(w);
      });
      reloadEngine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
      QVERIFY(!reloadEngine.rootObjects().isEmpty());
      QCOMPARE(reloadEngine.rootObjects().first()->property("activeThemeId").toString(), QStringLiteral("ember"));
    }

    // Corrupt/unknown persisted theme ID must fall back cleanly to default "spectre".
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("invalid_theme_id"));
    {
      QQmlApplicationEngine fallbackEngine;
      fallbackEngine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
      fallbackEngine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
      connect(&fallbackEngine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
        warnings.append(w);
      });
      fallbackEngine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
      QVERIFY(!fallbackEngine.rootObjects().isEmpty());
      QCOMPARE(fallbackEngine.rootObjects().first()->property("activeThemeId").toString(), QStringLiteral("spectre"));
    }

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "Theme QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings across all 5 themes and responsive layouts");
  }

  void testUiPerformanceAuditAndSafety() {
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    // Preserve the shared explicit QSettings key even on an early test failure.
    struct RestoreTheme {
      QSettings& settings;
      const bool had=settings.contains(QStringLiteral("screen/theme"));
      const QVariant prior=settings.value(QStringLiteral("screen/theme"));
      ~RestoreTheme() {
        if (had) settings.setValue(QStringLiteral("screen/theme"),prior);
        else settings.remove(QStringLiteral("screen/theme"));
        settings.sync();
      }
    } restoreTheme{studio.settings_};
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));

    // Create three synthetic stereo WAV tracks (20 s each at 48 kHz) so waveforms and playback
    // stay deterministic and completely offline.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeStereoWav = [](const QString& path, int seconds, double freqHz) -> bool {
      const int rate = 48000;
      const int frames = rate * seconds;
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return false;
      const quint32 dataBytes = static_cast<quint32>(frames * 2 * sizeof(qint16));
      const quint32 riffBytes = 36 + dataBytes;
      QDataStream s(&f);
      s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF", 4);
      s << riffBytes;
      s.writeRawData("WAVEfmt ", 8);
      s << quint32(16) << quint16(1) << quint16(2) << quint32(rate)
        << quint32(rate * 4) << quint16(4) << quint16(16);
      s.writeRawData("data", 4);
      s << dataBytes;
      constexpr double kTwoPi = 6.28318530717958647692;
      for (int i = 0; i < frames; ++i) {
        const double beatEnv = ((i % 24000) < 4000) ? 0.85 : 0.35;
        const double sample = beatEnv * std::sin(kTwoPi * freqHz * i / rate);
        const auto pcm = static_cast<qint16>(std::clamp(sample, -1.0, 1.0) * 28000.0);
        s << pcm << pcm;
      }
      return f.flush();
    };

    const QString trackA = dir.filePath(QStringLiteral("Alpha_124.wav"));
    const QString trackB = dir.filePath(QStringLiteral("Beta_126.wav"));
    const QString trackC = dir.filePath(QStringLiteral("Gamma_128.wav"));
    QVERIFY(writeStereoWav(trackA, 20, 220.0));
    QVERIFY(writeStereoWav(trackB, 20, 330.0));
    QVERIFY(writeStereoWav(trackC, 20, 440.0));

    QVERIFY(studio.openTrack(0, trackA));
    QVERIFY(studio.openTrack(1, trackB));
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckMediaMeta(0).value(QStringLiteral("wave")).toString().isEmpty(), 4000);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckMediaMeta(1).value(QStringLiteral("wave")).toString().isEmpty(), 4000);
    // Wait for final overview and any tempo analysis before measuring zero
    // steady-state metadata fetches. Provisional waves are allowed to update.
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value("waveProvisional").toBool() &&
                             !studio.deckTransportState(1).value("waveProvisional").toBool() &&
                             !studio.deckTransportState(0).value("bpmPending").toBool() &&
                             !studio.deckTransportState(1).value("bpmPending").toBool(), 15000);

    // 1. D-PERF1: Verify additive deckTransportState() vs legacy state() payload split.
    const QVariantMap full0 = studio.state(0);
    const QVariantMap fast0 = studio.deckTransportState(0);
    const QVariantMap meta0 = studio.deckMediaMeta(0);

    QVERIFY(!fast0.contains(QStringLiteral("wave")));
    QVERIFY(!fast0.contains(QStringLiteral("smallWave")));
    QVERIFY(!fast0.contains(QStringLiteral("cover")));
    QVERIFY(!fast0.contains(QStringLiteral("name")));
    QVERIFY(!fast0.contains(QStringLiteral("key")));
    QVERIFY(!fast0.contains(QStringLiteral("camelot")));
    QVERIFY(!fast0.contains(QStringLiteral("suggestedCues")));

    QCOMPARE(fast0.value(QStringLiteral("count")), full0.value(QStringLiteral("count")));
    QCOMPARE(fast0.value(QStringLiteral("rate")), full0.value(QStringLiteral("rate")));
    QCOMPARE(fast0.value(QStringLiteral("frame")), full0.value(QStringLiteral("frame")));
    QCOMPARE(fast0.value(QStringLiteral("playing")), full0.value(QStringLiteral("playing")));
    QCOMPARE(fast0.value(QStringLiteral("syncState")), full0.value(QStringLiteral("syncState")));
    QCOMPARE(fast0.value(QStringLiteral("automix")), full0.value(QStringLiteral("automix")));
    QCOMPARE(fast0.value(QStringLiteral("mediaRev")), meta0.value(QStringLiteral("mediaRev")));
    QVERIFY(meta0.value(QStringLiteral("mediaRev")).toULongLong() > 0);
    QCOMPARE(meta0.value(QStringLiteral("name")).toString(), full0.value(QStringLiteral("name")).toString());
    QCOMPARE(meta0.value(QStringLiteral("wave")).toString(), full0.value(QStringLiteral("wave")).toString());

    const qsizetype legacyWaveBytes =
        full0.value(QStringLiteral("wave")).toString().size() +
        full0.value(QStringLiteral("smallWave")).toString().size() +
        full0.value(QStringLiteral("cover")).toString().size() +
        full0.value(QStringLiteral("name")).toString().size();
    const qsizetype fastWaveBytes =
        fast0.value(QStringLiteral("wave")).toString().size() +
        fast0.value(QStringLiteral("smallWave")).toString().size() +
        fast0.value(QStringLiteral("cover")).toString().size() +
        fast0.value(QStringLiteral("name")).toString().size();
    QVERIFY(legacyWaveBytes > 512);
    QCOMPARE(fastWaveBytes, qsizetype(0));
    qInfo() << "[PERF-METRIC] state() vs deckTransportState() string payload per call:"
            << legacyWaveBytes << "chars ->" << fastWaveBytes << "chars"
            << "(keys:" << full0.size() << "->" << fast0.size() << ")";

    // Start both decks and open AppRoot.
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(0).value("playing").toBool() &&
                             studio.deckTransportState(1).value("playing").toBool(), 1500);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load in performance audit test");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);
    window->resize(1200, 780);
    window->show();
    (void)window->grabWindow();
    QTest::qWait(80);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };

    auto* live = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOriginalLive"));
    auto* waveA = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomWaveA"));
    auto* overview0 = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOverview0"));
    auto* phaseSeam = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPhaseSeam"));
    auto* quickAutomate = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomQuickAutomateButton"));
    auto* quickCrossfader = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomCrossfader"));
    auto* automateBanner = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomAutomateStatusBanner"));
    auto* crateBtn0 = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomCrateBtn0"));
    auto* zoomOutBtn = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomWaveZoomOut"));
    auto* zoomInBtn = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomWaveZoomIn"));
    auto* settingsDialog = window->findChild<QObject*>(QStringLiteral("phantomSettingsDialog"));
    auto* liveLibraryPopup = window->findChild<QObject*>(QStringLiteral("phantomLiveLibraryPopup"));
    auto* confirmLiveDialog = window->findChild<QObject*>(QStringLiteral("phantomConfirmReplacePlayingDialog"));
    auto* confirmPrepareDialog = window->findChild<QObject*>(QStringLiteral("phantomPrepareConfirmReplaceDialog"));
    QObject* themeObj = window->property("theme").value<QObject*>();
    QVERIFY(live && waveA && overview0 && phaseSeam && quickAutomate && quickCrossfader && automateBanner);
    QVERIFY(crateBtn0 && zoomOutBtn && zoomInBtn && settingsDialog && liveLibraryPopup);
    QVERIFY(confirmLiveDialog && confirmPrepareDialog && themeObj);

    // Stream live dual-deck audio while verifying zero steady-state deckMediaMeta refetches
    // and strict overlay Canvas repaint gating.
    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    std::atomic<bool> stopAudio{false};
    std::atomic<int> blocksPulled{0};
    std::atomic<int> nonFinite{0};
    std::atomic<int> silentBlocks{0};
    std::thread audioPull([&] {
      while (!stopAudio.load(std::memory_order_relaxed)) {
        const QByteArray blk = io.read(256 * 2 * sizeof(float));
        if (blk.size() == static_cast<qsizetype>(256 * 2 * sizeof(float))) {
          const auto* f = reinterpret_cast<const float*>(blk.constData());
          float pk = 0.0f;
          for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(f[i])) ++nonFinite;
            pk = std::max(pk, std::abs(f[i]));
          }
          if (pk < 1e-4f) ++silentBlocks;
          ++blocksPulled;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    struct PullGuard {
      djfila::EngineAudioIoDevice& io;
      std::atomic<bool>& stop;
      std::thread& worker;
      bool done = false;
      void finish() {
        if (done) return;
        done = true;
        stop.store(true, std::memory_order_relaxed);
        if (worker.joinable()) worker.join();
        io.setRealtimeActive(false);
        io.stopStream();
      }
      ~PullGuard() { finish(); }
    } pullGuard{io, stopAudio, audioPull};

    // Wait for initial render and snapshot settle.
    QTest::qWait(120);
    const bool canvasReady = waveA->property("available").toBool();
    auto* waveB = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomWaveB"));
    auto* expanded = window->findChild<QObject*>(QStringLiteral("phantomExpandedPlatter"));
    QVERIFY(waveB && expanded);
    if (canvasReady) {
      QTRY_VERIFY_WITH_TIMEOUT(overview0->property("overviewBuildCount").toInt() > 0, 1000);
    }
    const int overviewBuildBefore = overview0->property("overviewBuildCount").toInt();
    const int waveBReqBefore = waveB->property("paintRequestCount").toInt();
    const auto aStatic = waveA->property("staticRenderKey").toString();
    const auto bStatic = waveB->property("staticRenderKey").toString();
    const auto seamStatic = phaseSeam->property("staticRenderKey").toString();
    const int metaFetchesBefore = live->property("mediaMetaFetchCount").toInt();
    const int waveReqBefore = waveA->property("paintRequestCount").toInt();
    const int seamReqBefore = phaseSeam->property("paintRequestCount").toInt();
    const int overviewReqBefore = overview0->property("paintRequestCount").toInt();

    // Steady dual-deck streaming: no static spectral rebuild; limit routine
    // desktop Canvas motion work while the transport and audio still advance.
    QElapsedTimer motionWindow;
    motionWindow.start();
    QTest::qWait(330);
    const auto motionCap = (motionWindow.elapsed()+49)/50+1;
    const int metaFetchesAfter = live->property("mediaMetaFetchCount").toInt();
    const int waveReqUncovered = waveA->property("paintRequestCount").toInt() - waveReqBefore;
    const int seamReqUncovered = phaseSeam->property("paintRequestCount").toInt() - seamReqBefore;
    const int overviewReqUncovered = overview0->property("paintRequestCount").toInt() - overviewReqBefore;

    QCOMPARE(metaFetchesAfter - metaFetchesBefore, 0);
    if (canvasReady) {
      QVERIFY(waveReqUncovered > 0);
      QVERIFY(seamReqUncovered > 0);
      QCOMPARE(overview0->property("overviewBuildCount").toInt(),overviewBuildBefore);
      if (aStatic==waveA->property("staticRenderKey").toString()) QVERIFY(waveReqUncovered<=motionCap);
      if (bStatic==waveB->property("staticRenderKey").toString())
        QVERIFY(waveB->property("paintRequestCount").toInt()-waveBReqBefore<=motionCap);
      if (seamStatic==phaseSeam->property("staticRenderKey").toString()) QVERIFY(seamReqUncovered<=motionCap);
    }
    qInfo() << "[WINDOWS-WAVE] motion request cap" << motionCap
            << "overview spectral rebuild delta" << overview0->property("overviewBuildCount").toInt()-overviewBuildBefore;
    qInfo() << "[PERF-METRIC] Steady 330ms dual-deck playback: canvasReady =" << canvasReady
            << "mediaMetaFetchDelta =" << (metaFetchesAfter - metaFetchesBefore)
            << "waveAReqDelta =" << waveReqUncovered
            << "overview0ReqDelta =" << overviewReqUncovered
            << "seamReqDelta =" << seamReqUncovered;

    // Reproduce the reported physical Windows big-platter -> main view switch.
    QVERIFY(live->setProperty("big",1));
    QVERIFY(QMetaObject::invokeMethod(expanded,"open"));
    QTRY_VERIFY_WITH_TIMEOUT(live->property("coveredByOverlay").toBool(),1000);
    const auto aFrameBefore=studio.deckTransportState(0).value("frame").toLongLong();
    const auto bFrameBefore=studio.deckTransportState(1).value("frame").toLongLong();
    const std::array<QQuickItem*,4> hiddenScopes={waveA,waveB,phaseSeam,overview0};
    std::array<int,4> hiddenRequests{},hiddenPaints{};
    for(size_t i=0;i<hiddenScopes.size();++i) {
      hiddenRequests[i]=hiddenScopes[i]->property("paintRequestCount").toInt();
      hiddenPaints[i]=hiddenScopes[i]->property("paintCount").toInt();
    }
    QTest::qWait(180);
    for(size_t i=0;i<hiddenScopes.size();++i) {
      QCOMPARE(hiddenScopes[i]->property("paintRequestCount").toInt(),hiddenRequests[i]);
      QCOMPARE(hiddenScopes[i]->property("paintCount").toInt(),hiddenPaints[i]);
    }
    QVERIFY(studio.deckTransportState(0).value("playing").toBool());
    QVERIFY(studio.deckTransportState(1).value("playing").toBool());
    QVERIFY(studio.deckTransportState(0).value("frame").toLongLong()>aFrameBefore);
    QVERIFY(studio.deckTransportState(1).value("frame").toLongLong()>bFrameBefore);
    QVERIFY(QMetaObject::invokeMethod(expanded,"close"));
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("coveredByOverlay").toBool(),1000);
    if(canvasReady) QTRY_VERIFY_WITH_TIMEOUT(waveA->property("paintRequestCount").toInt()>hiddenRequests[0],1000);

    // 2. D-PERF2: Overlay Canvas paint guard (Settings modal from AppRoot & Live library popup).
    QVERIFY(QMetaObject::invokeMethod(settingsDialog, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(live->property("coveredByOverlay").toBool(), 1000);
    const int waveReqCoveredStart = waveA->property("paintRequestCount").toInt();
    const int wavePaintCoveredStart = waveA->property("paintCount").toInt();
    const int seamReqCoveredStart = phaseSeam->property("paintRequestCount").toInt();
    const int seamPaintCoveredStart = phaseSeam->property("paintCount").toInt();
    QTest::qWait(240);
    QCOMPARE(waveA->property("paintRequestCount").toInt() - waveReqCoveredStart, 0);
    QCOMPARE(waveA->property("paintCount").toInt() - wavePaintCoveredStart, 0);
    QCOMPARE(phaseSeam->property("paintRequestCount").toInt() - seamReqCoveredStart, 0);
    QCOMPARE(phaseSeam->property("paintCount").toInt() - seamPaintCoveredStart, 0);
    QVERIFY(QMetaObject::invokeMethod(settingsDialog, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("coveredByOverlay").toBool(), 1000);
    if (canvasReady) {
      QTRY_VERIFY_WITH_TIMEOUT(waveA->property("paintRequestCount").toInt() > waveReqCoveredStart, 1000);
    }

    // The enlarged Android crate must be a real touch target even where
    // its right edge overlaps the platter's rectangular touch area.
    QVERIFY(live->setProperty("touchMixer", true));
    window->resize(390, 844);
    QTest::qWait(80);
    QVERIFY(crateBtn0->width() >= 38.0 && crateBtn0->height() >= 38.0);
    auto* touch = QTest::createTouchDevice();
    const auto cratePoint = crateBtn0->mapToScene(QPointF(crateBtn0->width() - 4, crateBtn0->height() / 2)).toPoint();
    QVERIFY(QRect(QPoint{}, window->size()).contains(cratePoint));
    QTest::touchEvent(window, touch).press(0, cratePoint, window);
    QTest::touchEvent(window, touch).release(0, cratePoint, window);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value("scratching").toBool(), 1000);
    // Same overlay gating check for Live's internal library popup + scan button visibility.
    QTRY_VERIFY_WITH_TIMEOUT(live->property("coveredByOverlay").toBool(), 1000);
    auto* liveScanBtn = window->findChild<QObject*>(QStringLiteral("phantomLiveScanButton"));
    QVERIFY(liveScanBtn != nullptr);
    const int libCoveredStart = waveA->property("paintRequestCount").toInt();
    QTest::qWait(180);
    QCOMPARE(waveA->property("paintRequestCount").toInt() - libCoveredStart, 0);
    QVERIFY(QMetaObject::invokeMethod(liveLibraryPopup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("coveredByOverlay").toBool(), 1000);
    QVERIFY(live->setProperty("touchMixer", false));

    // 3. D-AUTO1 / D-AUTO2: Direct Automate button across portrait, landscape, and desktop + visible status.
    for (const QSize& sz : {QSize(390, 844), QSize(844, 390), QSize(640, 360), QSize(1200, 780)}) {
      window->resize(sz);
      QTest::qWait(35);
      QVERIFY2(quickAutomate->isVisible(), "Quick Automate button must stay visible on mobile and desktop");
      QVERIFY(quickAutomate->width() >= 60.0);
      QVERIFY(quickAutomate->height() >= 26.0);
      const QRectF windowRect(QPointF{}, QSizeF(sz));
      QVERIFY(windowRect.adjusted(-1,-1,1,1).contains(quickAutomate->mapRectToScene(quickAutomate->boundingRect())));
      QVERIFY(windowRect.adjusted(-1,-1,1,1).contains(quickCrossfader->mapRectToScene(quickCrossfader->boundingRect())));
    }
    // Pause Deck B while Deck A keeps streaming so one-tap Automate transitions Deck A -> Deck B.
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    QTest::qWait(40);
    window->resize(390,844);
    QTest::qWait(60);
    const auto automatePoint = quickAutomate->mapToScene(quickAutomate->boundingRect().center()).toPoint();
    QTest::touchEvent(window, touch).press(0, automatePoint, window);
    QTest::touchEvent(window, touch).release(0, automatePoint, window);
    QTRY_VERIFY_WITH_TIMEOUT(live->property("autoMixOn").toBool(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("automateStatusText").toString().isEmpty(), 1500);
    QVERIFY(automateBanner->isVisible());
    // Take over returns cleanly to manual control without stopping audio.
    QVERIFY(quickAutomate->property("text").toString() == QStringLiteral("Take over"));
    QTest::touchEvent(window, touch).press(0, automatePoint, window);
    QTest::touchEvent(window, touch).release(0, automatePoint, window);
    QTRY_VERIFY_WITH_TIMEOUT(!live->property("autoMixOn").toBool(), 1500);

    // Verify uninterrupted audio stream before pausing decks for load-confirmation checks.
    pullGuard.finish();
    QVERIFY(blocksPulled.load() > 15);
    QCOMPARE(nonFinite.load(), 0);
    QCOMPARE(silentBlocks.load(), 0);
    // Stale idle status must actually expire even if changed() preceded
    // the final 30ms transport snapshot of Automate's active state.
    QTRY_VERIFY_WITH_TIMEOUT(live->property("automateStatusText").toString().isEmpty(), 6500);
    QVERIFY(!automateBanner->isVisible());
    window->resize(1200,780);
    QTest::qWait(50);

    // 4. D-DISC1: Confirm before replacing a playing deck (Cancel preserves playback; Replace loads; paused deck loads immediately).
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    QVERIFY(QMetaObject::invokeMethod(live, "refreshState"));
    // Cache paused in QML, then start A without waiting for its UI poll.
    // The load guard must consult the current backend rather than that stale cache.
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QVERIFY(studio.deckTransportState(0).value("playing").toBool());
    const QString originalDeckAName = studio.deckMediaMeta(0).value(QStringLiteral("name")).toString();
    QVariant reqRet;
    QVERIFY(QMetaObject::invokeMethod(live, "requestLoadTrack", Q_RETURN_ARG(QVariant, reqRet),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, trackC),
                                      Q_ARG(QVariant, QStringLiteral("Gamma_128")),
                                      Q_ARG(QVariant, false), Q_ARG(QVariant, false)));
    QCOMPARE(reqRet.toBool(), false);
    QTRY_VERIFY_WITH_TIMEOUT(confirmLiveDialog->property("visible").toBool(), 1000);
    QCOMPARE(studio.deckMediaMeta(0).value(QStringLiteral("name")).toString(), originalDeckAName);
    QVERIFY(studio.deckTransportState(0).value(QStringLiteral("playing")).toBool());

    // Cancel keeps Track A playing uninterrupted.
    QVERIFY(QMetaObject::invokeMethod(confirmLiveDialog, "reject"));
    QTRY_VERIFY_WITH_TIMEOUT(!confirmLiveDialog->property("visible").toBool(), 1000);
    QCOMPARE(studio.deckMediaMeta(0).value(QStringLiteral("name")).toString(), originalDeckAName);
    QVERIFY(studio.deckTransportState(0).value(QStringLiteral("playing")).toBool());

    // Second request + Accept replaces Deck A with Track C.
    QVERIFY(QMetaObject::invokeMethod(live, "requestLoadTrack", Q_RETURN_ARG(QVariant, reqRet),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, trackC),
                                      Q_ARG(QVariant, QStringLiteral("Gamma_128")),
                                      Q_ARG(QVariant, false), Q_ARG(QVariant, false)));
    QTRY_VERIFY_WITH_TIMEOUT(confirmLiveDialog->property("visible").toBool(), 1000);
    QVERIFY(QMetaObject::invokeMethod(confirmLiveDialog, "accept"));
    QTRY_VERIFY_WITH_TIMEOUT(!confirmLiveDialog->property("visible").toBool(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckMediaMeta(0).value(QStringLiteral("name")).toString().contains(QStringLiteral("Gamma")), 2000);

    // Loading onto PAUSED Deck B must happen immediately without opening the confirm dialog.
    QVERIFY(QMetaObject::invokeMethod(live, "refreshState"));
    QVERIFY(QMetaObject::invokeMethod(live, "requestLoadTrack", Q_RETURN_ARG(QVariant, reqRet),
                                      Q_ARG(QVariant, 1), Q_ARG(QVariant, trackC),
                                      Q_ARG(QVariant, QStringLiteral("Gamma_128")),
                                      Q_ARG(QVariant, false), Q_ARG(QVariant, false)));
    QCOMPARE(reqRet.toBool(), true);
    QVERIFY(!confirmLiveDialog->property("visible").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckMediaMeta(1).value(QStringLiteral("name")).toString().contains(QStringLiteral("Gamma")), 2000);

    // AppRoot PrepareLibrary guard: playing Deck A opens confirmPrepareDialog; Back dismisses it.
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QTest::qWait(40);
    QVariant prepRet;
    QVERIFY(QMetaObject::invokeMethod(window, "requestSafeTrackLoad", Q_RETURN_ARG(QVariant, prepRet),
                                      Q_ARG(QVariant, 0), Q_ARG(QVariant, trackA),
                                      Q_ARG(QVariant, QStringLiteral("Alpha_124")), Q_ARG(QVariant, false)));
    QCOMPARE(prepRet.toBool(), false);
    QTRY_VERIFY_WITH_TIMEOUT(confirmPrepareDialog->property("visible").toBool(), 1000);
    QVariant backRet;
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QCOMPARE(backRet.toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!confirmPrepareDialog->property("visible").toBool(), 1000);

    // 5. D-PERF2 pixel-quantized overview renderKey verification (sub-pixel advance skips repaint).
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    QTest::qWait(60);
    const double framesPerPixel = double(studio.deckTransportState(0).value("count").toLongLong()) / qMax(1, qRound(overview0->width()));
    const double frameOnPixel = double(std::llround(30 * framesPerPixel));
    studio.audioEngine().deck(0).playhead = frameOnPixel;
    QTest::qWait(70);
    const QString ovPaintKey0 = overview0->property("paintKey").toString();
    const QString ovRenderKey0 = overview0->property("renderKey").toString();
    const int ovReq0 = overview0->property("paintRequestCount").toInt();
    // Advance 16 frames from a pixel center: paintKey changes, renderKey stays constant.
    studio.audioEngine().deck(0).playhead = frameOnPixel + 16.0;
    QTRY_VERIFY_WITH_TIMEOUT(overview0->property("paintKey").toString() != ovPaintKey0, 1000);
    QCOMPARE(overview0->property("renderKey").toString(), ovRenderKey0);
    QCOMPARE(overview0->property("paintRequestCount").toInt() - ovReq0, 0);
    // Advance by 2 seconds: renderKey changes and schedules repaint.
    studio.audioEngine().deck(0).playhead = frameOnPixel + 96000.0;
    QTRY_VERIFY_WITH_TIMEOUT(overview0->property("renderKey").toString() != ovRenderKey0, 1000);
    if (canvasReady) {
      QVERIFY(overview0->property("paintRequestCount").toInt() > ovReq0);
    }

    // 6. D-TH1: Verify Club Classic WCAG-AA PLAY contrast token (#1769E0) + all 5 themes with zero warnings.
    for (const QString& tid : {QStringLiteral("club_classic"), QStringLiteral("ice"),
                               QStringLiteral("ember"), QStringLiteral("mono"), QStringLiteral("spectre")}) {
      QVERIFY(QMetaObject::invokeMethod(window, "setTheme", Q_ARG(QVariant, tid)));
      QTest::qWait(30);
      if (tid == QStringLiteral("club_classic")) {
        QCOMPARE(themeObj->property("playDeckA").value<QColor>(), QColor(QStringLiteral("#1769E0")));
        QCOMPARE(themeObj->property("playDeckB").value<QColor>(), QColor(QStringLiteral("#1769E0")));
      }
      QCOMPARE(themeObj->property("meterClip").value<QColor>(), QColor(QStringLiteral("#EF4444")));
    }

    // 7. A hidden load must not fetch large waveform metadata. Force the
    // same provisional-wave state seen while the index worker is paused.
    const QString trackD = dir.filePath(QStringLiteral("Delta_provisional_unique.wav"));
    const QString trackE = dir.filePath(QStringLiteral("Epsilon_provisional_unique.wav"));
    QVERIFY(writeStereoWav(trackD, 20, 271.0));
    QVERIFY(writeStereoWav(trackE, 20, 397.0));
    window->setProperty("activeWorkspace", 5);
    QTRY_VERIFY_WITH_TIMEOUT(!live->isVisible(), 1500);
    studio.setConcertMode(true);
    const int hiddenFetches = live->property("mediaMetaFetchCount").toInt();
    QVERIFY(studio.openTrack(0, trackD));
    QVERIFY(studio.openTrack(1, trackE));
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckMediaMeta(0).value("name").toString().contains("Delta") &&
                             studio.deckMediaMeta(1).value("name").toString().contains("Epsilon"), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(0).value("waveProvisional").toBool() &&
                             studio.deckTransportState(1).value("waveProvisional").toBool(), 5000);
    QCOMPARE(live->property("mediaMetaFetchCount").toInt(), hiddenFetches);
    window->setProperty("activeWorkspace", 0);
    QTRY_VERIFY_WITH_TIMEOUT(live->isVisible(), 1500);
    studio.setConcertMode(true); // keep both deck overviews provisional for the refresh gate
    auto stamp = [&](int d) {
      QVariant result;
      if (!QMetaObject::invokeMethod(live, "provisionalFetchedAt", Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, d))) return qint64(-1);
      return result.toLongLong();
    };
    const qint64 stampA0 = stamp(0), stampB0 = stamp(1);
    QVERIFY(stampA0 > 0 && stampB0 > 0);
    QTRY_VERIFY_WITH_TIMEOUT(stamp(0) > stampA0 && stamp(1) > stampB0, 1800);
    QVERIFY(studio.deckTransportState(0).value("waveProvisional").toBool());
    QVERIFY(studio.deckTransportState(1).value("waveProvisional").toBool());
    studio.setConcertMode(false);
    // Both real loads were intentionally skipped by the performance guard.
    // A resumed guard must finish them without reloading or replacing tracks.
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value("waveProvisional").toBool() &&
                             !studio.deckTransportState(1).value("waveProvisional").toBool(),20000);
    QVERIFY(!studio.deckMediaMeta(0).value("smallWave").toString().isEmpty());
    QVERIFY(!studio.deckMediaMeta(1).value("smallWave").toString().isEmpty());
    QVERIFY(studio.deckMediaMeta(0).value("name").toString().contains("Delta"));
    QVERIFY(studio.deckMediaMeta(1).value("name").toString().contains("Epsilon"));

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "PerfAudit QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings in UI performance audit & safety suite");
  }
  void testReleaseReadinessUiAuditAndBenchmarks() {
    ScanRootSettingsIsolation scanRoots;
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    // Restore the shared explicit theme setting even if an assertion fails.
    struct RestoreTheme {
      QSettings& settings;
      const bool had=settings.contains(QStringLiteral("screen/theme"));
      const QVariant prior=settings.value(QStringLiteral("screen/theme"));
      ~RestoreTheme() {
        if (had) settings.setValue(QStringLiteral("screen/theme"),prior);
        else settings.remove(QStringLiteral("screen/theme"));
        settings.sync();
      }
    } restoreTheme{studio.settings_};
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeWav = [](const QString& path, double seconds, double freqHz, bool pulsed124Bpm) -> bool {
      const int rate = 48000;
      const int frames = std::max(480, static_cast<int>(rate * seconds));
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return false;
      const quint32 dataBytes = static_cast<quint32>(frames * 2 * sizeof(qint16));
      const quint32 riffBytes = 36 + dataBytes;
      QDataStream s(&f);
      s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF", 4);
      s << riffBytes;
      s.writeRawData("WAVEfmt ", 8);
      s << quint32(16) << quint16(1) << quint16(2) << quint32(rate)
        << quint32(rate * 4) << quint16(4) << quint16(16);
      s.writeRawData("data", 4);
      s << dataBytes;
      constexpr double kTwoPi = 6.28318530717958647692;
      const double beatSamples = rate * 60.0 / 124.0;
      for (int i = 0; i < frames; ++i) {
        double sample = 0.0;
        if (pulsed124Bpm) {
          const double beatPhase = std::fmod(static_cast<double>(i), beatSamples) / rate;
          const double kick = std::sin(kTwoPi * (55.0 + 115.0 * std::exp(-beatPhase * 36.0)) * beatPhase)
                              * std::exp(-beatPhase * 16.0) * 0.78;
          const double tone = std::sin(kTwoPi * freqHz * i / rate) * 0.16;
          sample = std::clamp(kick + tone, -0.95, 0.95);
        } else {
          // Pure steady unmodulated sine wave: no rhythmic onset / beat grid.
          sample = std::sin(kTwoPi * freqHz * i / rate) * 0.35;
        }
        const auto pcm = static_cast<qint16>(sample * 28000.0);
        s << pcm << pcm;
      }
      return f.flush();
    };

    const QString beatTrack = dir.filePath(QStringLiteral("Kick124_Groove.wav"));
    const QString droneTrack = dir.filePath(QStringLiteral("Beatless_Drone.wav"));
    QVERIFY(writeWav(beatTrack, 24.0, 220.0, true));
    QVERIFY(writeWav(droneTrack, 24.0, 261.63, false));

    // Create a 120-track real library folder to benchmark large-library scanning, precomputed
    // haystack search, and scrolling during live dual-deck playback.
    QDir libDir(dir.filePath(QStringLiteral("large_lib")));
    QVERIFY(libDir.mkpath(QStringLiteral(".")));
    for (int i = 0; i < 120; ++i) {
      const QString name = (i == 77)
          ? QStringLiteral("Phantom_Needle_Track_077.wav")
          : QStringLiteral("Synth_Crate_Track_%1.wav").arg(i, 3, 10, QLatin1Char('0'));
      QVERIFY(writeWav(libDir.filePath(name), 0.05, 180.0 + (i % 12) * 20.0, false));
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load in release readiness audit");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);
    window->resize(1200, 780);
    window->show();
    (void)window->grabWindow();
    QTest::qWait(60);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };

    auto* live = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOriginalLive"));
    auto* smartPanel = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomSmartPanel"));
    auto* stageView = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomStageView"));
    auto* soundcheck = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomSoundcheck"));
    auto* fourDeck = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomFourDeckView"));
    auto* midiDrawer = window->findChild<QObject*>(QStringLiteral("phantomMidiDrawer"));
    QVERIFY(live && smartPanel && stageView && soundcheck && fourDeck && midiDrawer);

    // 1. Empty SmartPanel confidence label must not claim "Grid 0% Key 0%".
    auto* smartConf = findVisual(findVisual, smartPanel, QStringLiteral("phantomSmartConfidenceLabel"));
    QVERIFY(smartConf != nullptr);
    QVERIFY(!smartConf->property("text").toString().contains(QStringLiteral("NaN")));
    QVERIFY(smartConf->property("text").toString().contains(QStringLiteral("Load tracks")));

    // Hidden workspaces must not fetch full waveform metadata during these loads.
    const int hiddenSmartMeta = smartPanel->property("mediaMetaFetchCount").toInt();
    const int hiddenSmartRecs = smartPanel->property("recommendationsFetchCount").toInt();
    const int hiddenFourMeta = fourDeck->property("mediaMetaFetchCount").toInt();

    // 2. Load real 124 BPM beat fixture on Deck A and beatless sine on Deck B (BPM 182 check).
    QVERIFY(studio.openTrack(0, beatTrack));
    QVERIFY(studio.openTrack(1, droneTrack));
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(0).value(QStringLiteral("count")).toLongLong() > 0 &&
                             studio.deckTransportState(0).value(QStringLiteral("bpm")).toDouble() > 100.0, 8000);
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(1).value(QStringLiteral("count")).toLongLong() > 0 &&
                             studio.deckTransportState(1).value(QStringLiteral("bpmState")).toString() == QStringLiteral("unknown"), 8000);
    QCOMPARE(studio.deckTransportState(1).value(QStringLiteral("bpm")).toDouble(), 0.0);
    QCOMPARE(smartPanel->property("mediaMetaFetchCount").toInt(), hiddenSmartMeta);
    QCOMPARE(smartPanel->property("recommendationsFetchCount").toInt(), hiddenSmartRecs);
    QCOMPARE(fourDeck->property("mediaMetaFetchCount").toInt(), hiddenFourMeta);

    QTest::qWait(80);
    auto* bpmLblA = findVisual(findVisual, live, QStringLiteral("phantomDeckBpm0"));
    auto* bpmLblB = findVisual(findVisual, live, QStringLiteral("phantomDeckBpm1"));
    QVERIFY(bpmLblA && bpmLblB);
    QTRY_VERIFY_WITH_TIMEOUT(bpmLblA->property("text").toString().contains(QStringLiteral("BPM")), 1500);
    QTRY_COMPARE_WITH_TIMEOUT(bpmLblB->property("text").toString(), QStringLiteral("BPM unknown"), 1500);

    // 3. Deck Echo is implemented; independent Pad FX mode 3 remains unavailable.
    live->setProperty("touchMixer", false);
    live->setProperty("hubOpen", true);
    QTest::qWait(50);
    auto* echoDial0 = findVisual(findVisual, live, QStringLiteral("phantomDeck0EchoDial"));
    QVERIFY(echoDial0 != nullptr);
    QCOMPARE(echoDial0->isEnabled(), true);
    live->setProperty("hubOpen", false);
    QTest::qWait(40);

    auto* padModeBtn0 = findVisual(findVisual, live, QStringLiteral("phantomPadModeBtn0"));
    auto* fxBadge0 = findVisual(findVisual, live, QStringLiteral("phantomDeck0FxUnavailableBadge"));
    QVERIFY(padModeBtn0 && fxBadge0);
    QCOMPARE(fxBadge0->isVisible(), false);
    for (int tap = 0; tap < 3; ++tap) {
      QVERIFY(QMetaObject::invokeMethod(padModeBtn0, "click"));
    }
    QTRY_VERIFY_WITH_TIMEOUT(!fxBadge0->isVisible(), 1000); // individual unsupported pads are labeled N/A
    auto* fxPad0 = findVisual(findVisual, live, QStringLiteral("phantomDeck0FxPad0"));
    QVERIFY(fxPad0 != nullptr);
    QCOMPARE(fxPad0->isEnabled(), false);
    QVERIFY(QMetaObject::invokeMethod(padModeBtn0, "click")); // mode 4 Sampler
    QTRY_VERIFY_WITH_TIMEOUT(!fxBadge0->isVisible(), 1000);
    QVERIFY(QMetaObject::invokeMethod(padModeBtn0, "click")); // back to mode 0 Cues

    // 4. Start live dual-deck audio streaming to verify continuity through workspace switches,
    // SmartPanel grid tools, StageView live state, FourDeckView perf, and 120-track search.
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    std::atomic<bool> stopAudio{false};
    std::atomic<int> blocksPulled{0};
    std::atomic<int> nonFinite{0};
    std::atomic<int> silentBlocks{0};
    std::thread audioPull([&] {
      while (!stopAudio.load(std::memory_order_relaxed)) {
        const QByteArray blk = io.read(256 * 2 * sizeof(float));
        if (blk.size() == static_cast<qsizetype>(256 * 2 * sizeof(float))) {
          const auto* f = reinterpret_cast<const float*>(blk.constData());
          float pk = 0.0f;
          for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(f[i])) ++nonFinite;
            pk = std::max(pk, std::abs(f[i]));
          }
          if (pk < 1e-4f) ++silentBlocks;
          ++blocksPulled;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    struct PullGuard {
      djfila::EngineAudioIoDevice& io;
      std::atomic<bool>& stop;
      std::thread& worker;
      bool done = false;
      void finish() {
        if (done) return;
        done = true;
        stop.store(true, std::memory_order_relaxed);
        if (worker.joinable()) worker.join();
        io.setRealtimeActive(false);
        io.stopStream();
      }
      ~PullGuard() { finish(); }
    } pullGuard{io, stopAudio, audioPull};

    // 5. StageView live transport & track name wiring (Workspace 2).
    window->setProperty("activeWorkspace", 2);
    QTest::qWait(130);
    auto* stageBtnA = findVisual(findVisual, stageView, QStringLiteral("phantomStageDeckBtn0"));
    QVERIFY(stageBtnA != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(stageBtnA->property("highlighted").toBool(), 1500);
    QVERIFY(stageBtnA->property("text").toString().contains(QStringLiteral("Kick124")));
    QVERIFY(stageBtnA->property("text").toString().contains(QStringLiteral("PLAYING")));

    // 6. Soundcheck venue feedback & honest headphone button (Workspace 3).
    window->setProperty("activeWorkspace", 3);
    QTest::qWait(60);
    auto* saveVenueBtn = findVisual(findVisual, soundcheck, QStringLiteral("phantomSaveVenueBtn"));
    auto* venueFeedback = findVisual(findVisual, soundcheck, QStringLiteral("phantomVenueFeedback"));
    auto* hpTestBtn = findVisual(findVisual, soundcheck, QStringLiteral("phantomSoundcheckHeadphoneBtn"));
    QVERIFY(saveVenueBtn && venueFeedback && hpTestBtn);
    const auto actualCue = studio.hardwareCapsMap();
    QCOMPARE(hpTestBtn->isEnabled(), actualCue.value("hasHeadphoneBus").toBool() || actualCue.value("splitCueRouted").toBool());
    QVERIFY(QMetaObject::invokeMethod(saveVenueBtn, "click"));
    QTRY_VERIFY_WITH_TIMEOUT(venueFeedback->property("text").toString().contains(QStringLiteral("Saved venue profile")), 1000);

    // 7. SmartPanel real backend grid controls, preview button & recommendations card (Workspace 4).
    window->setProperty("activeWorkspace", 4);
    QTest::qWait(80);
    auto* downbeatBtn = findVisual(findVisual, smartPanel, QStringLiteral("phantomGridDownbeatBtn"));
    auto* nudgeBtn = findVisual(findVisual, smartPanel, QStringLiteral("phantomGridNudgeRightBtn"));
    auto* previewBtn = findVisual(findVisual, smartPanel, QStringLiteral("phantomSmartPreviewButton"));
    auto* smartFb = findVisual(findVisual, smartPanel, QStringLiteral("phantomSmartFeedback"));
    QVERIFY(downbeatBtn && nudgeBtn && previewBtn && smartFb);
    QVERIFY(studio.deckTransportState(1).value("playing").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!previewBtn->isEnabled(), 1500);
    // A real warning action must suppress the backend's current session alert.
    auto* dismissGrid = findVisual(findVisual, smartPanel, QStringLiteral("phantomAlertDismiss_uncertain_grid_1"));
    QVERIFY(dismissGrid);
    QVERIFY(QMetaObject::invokeMethod(dismissGrid, "click"));
    for (const auto& item : studio.actionableAlerts())
      QVERIFY(item.toMap().value("id").toString() != QStringLiteral("uncertain_grid_1"));
    QTRY_VERIFY_WITH_TIMEOUT(downbeatBtn->isEnabled(), 1500);
    QVERIFY(QMetaObject::invokeMethod(downbeatBtn, "click"));
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(0).value(QStringLiteral("gridConfirmed")).toBool(), 1000);
    QVERIFY(smartFb->property("text").toString().contains(QStringLiteral("Downbeat")));
    const qint64 beatBefore = studio.deckTransportState(0).value(QStringLiteral("beatFrame")).toLongLong();
    const int recsBeforeNudge = smartPanel->property("recommendationsFetchCount").toInt();
    QVERIFY(QMetaObject::invokeMethod(nudgeBtn, "click"));
    QTRY_VERIFY_WITH_TIMEOUT(studio.deckTransportState(0).value(QStringLiteral("beatFrame")).toLongLong() != beatBefore, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(smartPanel->property("recommendationsFetchCount").toInt() > recsBeforeNudge, 2000);
    auto waveformSettled=[&] {
      const auto a=studio.deckTransportState(0),b=studio.deckTransportState(1);
      return !a.value("waveProvisional").toBool() && !b.value("waveProvisional").toBool() &&
             !a.value("bpmPending").toBool() && !b.value("bpmPending").toBool();
    };
    QElapsedTimer settleWatch;settleWatch.start();
    bool printedSettleDiagnostic=false;
    auto settleWithDiagnostic=[&] {
      const bool settled=waveformSettled();
      if(!settled && settleWatch.elapsed()>9000 && !printedSettleDiagnostic) {
        printedSettleDiagnostic=true;
        qInfo()<<"[RELEASE-BENCH] overview settlement"
               <<"paused"<<studio.pauseIndex_.load()
               <<"cooldown"<<studio.cooldownTicks_
               <<"wave A/B"<<studio.deckMeta_[0].overviewPending<<studio.deckMeta_[0].overviewDone
               <<studio.deckMeta_[1].overviewPending<<studio.deckMeta_[1].overviewDone
               <<"bpm A/B"<<studio.deckTransportState(0).value("bpmPending")<<studio.deckTransportState(1).value("bpmPending");
      }
      return settled;
    };
    QTRY_VERIFY_WITH_TIMEOUT(settleWithDiagnostic(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!smartPanel->property("recommendationRefreshPending").toBool(), 2000);
    const int settledRecs = smartPanel->property("recommendationsFetchCount").toInt();
    const int settledMeta = smartPanel->property("mediaMetaFetchCount").toInt();
    for (int n = 0; n < 4; ++n) {
      studio.setSmartMode(studio.smartMode()); // generic changed signal, no catalog/revision change
      QTest::qWait(100);
    }
    QTest::qWait(450);
    QCOMPARE(smartPanel->property("recommendationsFetchCount").toInt(), settledRecs);
    QCOMPARE(smartPanel->property("mediaMetaFetchCount").toInt(), settledMeta);

    // 8. FourDeckView steady-state polling perf benchmark (Workspace 6: 0 mediaMeta refetches during playback!).
    window->setProperty("activeWorkspace", 6);
    QTRY_VERIFY_WITH_TIMEOUT(fourDeck->property("mediaMetaFetchCount").toInt() > hiddenFourMeta, 1500);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value("waveProvisional").toBool() &&
                             !studio.deckTransportState(1).value("waveProvisional").toBool() &&
                             !studio.deckTransportState(0).value("bpmPending").toBool() &&
                             !studio.deckTransportState(1).value("bpmPending").toBool(), 10000);
    QTest::qWait(100);
    const int fdMetaBefore = fourDeck->property("mediaMetaFetchCount").toInt();
    QTest::qWait(320);
    const int fdMetaDelta = fourDeck->property("mediaMetaFetchCount").toInt() - fdMetaBefore;
    QCOMPARE(fdMetaDelta, 0);
    qInfo() << "[RELEASE-BENCH] FourDeckView 320ms steady 4-deck poll: mediaMetaFetchDelta =" << fdMetaDelta;

    // 9. Large-library (120 tracks) scan + PrepareLibrary search & scroll benchmark during live playback.
    window->setProperty("activeWorkspace", 0);
    window->setProperty("desktopLibraryOpen", true);
    studio.scanFolder(QUrl::fromLocalFile(libDir.absolutePath()));
    QTRY_VERIFY_WITH_TIMEOUT(!studio.libraryScanning() && studio.libraryEntries().size() >= 120, 15000);
    QTest::qWait(80);

    auto* prepareSearch = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPrepareSearch"));
    auto* prepareTracks = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPrepareTracks"));
    QVERIFY(prepareSearch && prepareTracks);
    QTRY_VERIFY_WITH_TIMEOUT(prepareTracks->property("count").toInt() >= 120, 2000);
    const int totalCount = prepareTracks->property("count").toInt();

    QElapsedTimer searchTimer;
    searchTimer.start();
    prepareSearch->setProperty("text", QStringLiteral("Needle_Track_077"));
    QTRY_COMPARE_WITH_TIMEOUT(prepareTracks->property("count").toInt(), 1, 1500);
    const qint64 searchMs = searchTimer.elapsed();

    prepareSearch->setProperty("text", QString());
    QTRY_COMPARE_WITH_TIMEOUT(prepareTracks->property("count").toInt(), totalCount, 1500);
    prepareTracks->setProperty("contentY", 1200.0);
    QTest::qWait(30);
    prepareTracks->setProperty("contentY", 0.0);
    window->setProperty("desktopLibraryOpen", false);
    qInfo() << "[RELEASE-BENCH] Large library (" << totalCount << " tracks) debounced search settled in" << searchMs << "ms";

    // 10. MIDI panel Save/Load profile buttons + responsive rotation across all 5 themes.
    QVERIFY(QMetaObject::invokeMethod(midiDrawer, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(midiDrawer->property("opened").toBool(), 1500);
    QVERIFY(window->findChild<QObject*>(QStringLiteral("phantomMidiSaveProfileBtn")) != nullptr);
    QVERIFY(window->findChild<QObject*>(QStringLiteral("phantomMidiLoadProfileBtn")) != nullptr);
    QVariant backRet;
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QCOMPARE(backRet.toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!midiDrawer->property("visible").toBool(), 1500);

    const QList<QSize> sizes = {QSize(390, 844), QSize(640, 360), QSize(844, 390), QSize(1200, 780)};
    const QStringList themes = {QStringLiteral("club_classic"), QStringLiteral("ice"),
                                QStringLiteral("ember"), QStringLiteral("mono"), QStringLiteral("spectre")};
    for (int i = 0; i < themes.size(); ++i) {
      window->resize(sizes[i % sizes.size()]);
      QVERIFY(QMetaObject::invokeMethod(window, "setTheme", Q_ARG(QVariant, themes[i])));
      QTest::qWait(35);
    }

    pullGuard.finish();
    QVERIFY(blocksPulled.load() > 25);
    QCOMPARE(nonFinite.load(), 0);
    QCOMPARE(silentBlocks.load(), 0);
    qInfo() << "[RELEASE-BENCH] Continuous dual-deck pull across all workspaces/search/rotations: blocks ="
            << blocksPulled.load() << "nonFinite =" << nonFinite.load() << "silent =" << silentBlocks.load();

    // Even if the output route changes, the visible Stop button must still
    // release an already active private preview. Use deterministic 4ch IO.
    window->setProperty("activeWorkspace", 4);
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 1}, {"op", "seek"}, {"value", 0}});
    djfila::HardwareCapabilities previewCaps;
    previewCaps.physicalOutputChannels = 4;
    studio.audioEngine().setHardwareCapabilities(previewCaps);
    io.startStream(256, 4);
    struct PreviewGuard {
      djfila::StudioBackend& studio;
      djfila::EngineAudioIoDevice& io;
      ~PreviewGuard() { studio.stopTransitionPreview(); io.stopStream(); }
    } previewGuard{studio, io};
    QVERIFY(io.setPair(1, 2, 1.0f));
    QVERIFY(studio.startTransitionPreview(0, 1));
    QTRY_VERIFY_WITH_TIMEOUT(previewBtn->isEnabled() && previewBtn->property("text").toString().contains("Stop Preview"), 1500);
    QVERIFY(QMetaObject::invokeMethod(previewBtn, "click"));
    QTRY_COMPARE_WITH_TIMEOUT(studio.transitionPreviewDeck(), -1, 1500);
    QVERIFY(!studio.deckTransportState(1).value("cuePreview").toBool());
    QVERIFY(!studio.deckTransportState(1).value("playing").toBool());

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "ReleaseReadiness QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings in release-readiness UI audit");
  }

  void testPhantomLinkUiPortraitLandscapeThemesAndPairingFlow() {
    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    struct RestoreThemeAndLink {
      djfila::StudioBackend& s;
      QSettings& settings;
      const bool had = settings.contains(QStringLiteral("screen/theme"));
      const QVariant prior = settings.value(QStringLiteral("screen/theme"));
      ~RestoreThemeAndLink() {
        s.linkStopSession();
        if (had) settings.setValue(QStringLiteral("screen/theme"), prior);
        else settings.remove(QStringLiteral("screen/theme"));
        settings.sync();
      }
    } cleanup{studio, studio.settings_};
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load in Phantom Link UI test");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);
    window->resize(1200, 760);
    window->show();
    window->setProperty("activeWorkspace", 7);
    QTest::qWait(60);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };

    auto* linkPage = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkPage"));
    auto* statusCard = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkStatusCard"));
    auto* advToggle = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkAdvancedToggle"));
    auto* advBody = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkAdvancedBody"));
    auto* hostPinLabel = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkHostPinLabel"));
    auto* errorBanner = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkErrorBanner"));
    auto* errorText = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkErrorText"));
    auto* pinInput = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkPinInput"));
    auto* stopBtn = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomLinkStopButton"));
    QVERIFY(linkPage && statusCard && advToggle && advBody && hostPinLabel && errorBanner && errorText && pinInput && stopBtn);

    // 1. Advanced network settings MUST be collapsed by default and toggle cleanly.
    QVERIFY(!linkPage->property("showAdvanced").toBool());
    QVERIFY(!advBody->isVisible());
    QVERIFY(QMetaObject::invokeMethod(advToggle, "click"));
    QTRY_VERIFY_WITH_TIMEOUT(linkPage->property("showAdvanced").toBool() && advBody->isVisible(), 1000);
    QVERIFY(QMetaObject::invokeMethod(advToggle, "click"));
    QTRY_VERIFY_WITH_TIMEOUT(!linkPage->property("showAdvanced").toBool() && !advBody->isVisible(), 1000);

    // 2. Starting Host Session shows formatted 6-digit PIN ("XXX XXX") and Stop button.
    studio.linkStartHost(1, QStringLiteral("WindowsBooth"), 0, false);
    QTRY_COMPARE_WITH_TIMEOUT(studio.linkState().value(QStringLiteral("role")).toString(),
                              QStringLiteral("host"), 3000);
    const QString rawPin = studio.linkPairingInfo().value(QStringLiteral("pin")).toString();
    QCOMPARE(rawPin.size(), 6);
    const QString formattedPin = rawPin.left(3) + QLatin1Char(' ') + rawPin.mid(3);
    QTRY_COMPARE_WITH_TIMEOUT(hostPinLabel->property("text").toString(), formattedPin, 2000);
    QVERIFY(stopBtn->isVisible());

    // Restore Access confirmation must lay out independently of its wrapped
    // message, even on narrow Android and short landscape viewports.
    auto* restoreDialog = window->findChild<QObject*>(QStringLiteral("phantomRestoreAccessDialog"));
    QVERIFY(restoreDialog);
    for (const QSize size : {QSize(390,844), QSize(844,390), QSize(1200,760)}) {
      window->resize(size);
      QVERIFY(restoreDialog->setProperty("deviceName", QStringLiteral("A very long previously paired controller name")));
      QVERIFY(QMetaObject::invokeMethod(restoreDialog, "open"));
      QTRY_VERIFY_WITH_TIMEOUT(restoreDialog->property("opened").toBool(), 1500);
      QVERIFY(restoreDialog->property("height").toDouble() > 0);
      QVERIFY(restoreDialog->property("height").toDouble() <= window->height());
      QVERIFY(restoreDialog->property("width").toDouble() <= window->width());
      QVERIFY(QMetaObject::invokeMethod(restoreDialog, "reject"));
      QTRY_VERIFY_WITH_TIMEOUT(!restoreDialog->property("opened").toBool(), 1500);
    }

    // 3. Stopping Host and entering invalid connection triggers clear inline error banner.
    studio.linkStopSession();
    QTRY_COMPARE_WITH_TIMEOUT(studio.linkState().value(QStringLiteral("role")).toString(),
                              QStringLiteral("standalone"), 3000);
    studio.linkConnectManual(QString(), 0, QString());
    QTRY_VERIFY_WITH_TIMEOUT(errorBanner->isVisible(), 3000);
    QVERIFY(!errorText->property("text").toString().isEmpty());

    // 4. Typed PIN and selected host MUST survive portrait/landscape rotations and all 5 themes.
    linkPage->setProperty("selectedHostIp", QStringLiteral("192.168.1.42"));
    linkPage->setProperty("selectedHostPort", 48200);
    linkPage->setProperty("selectedHostName", QStringLiteral("BoothPC"));
    linkPage->setProperty("selectedHostPaired", false);
    pinInput->setProperty("text", QStringLiteral("4829"));
    QTest::qWait(20);

    const QList<QSize> viewports = {
      QSize(390, 844),  // Android portrait
      QSize(844, 390),  // Android landscape
      QSize(1200, 760)  // Windows desktop
    };
    const QStringList themes = {
      QStringLiteral("spectre"),
      QStringLiteral("club_classic"),
      QStringLiteral("ice"),
      QStringLiteral("ember"),
      QStringLiteral("mono")
    };
    for (int i = 0; i < themes.size(); ++i) {
      window->resize(viewports[i % viewports.size()]);
      QVERIFY(QMetaObject::invokeMethod(window, "setTheme", Q_ARG(QVariant, themes[i])));
      QTest::qWait(35);
      QCOMPARE(pinInput->property("text").toString(), QStringLiteral("4829"));
      QCOMPARE(linkPage->property("selectedHostIp").toString(), QStringLiteral("192.168.1.42"));
      QVERIFY(statusCard->width() > 200 && statusCard->width() <= window->width());
    }

    // 5. Verify components/LinkPanel.qml loads cleanly with PhantomTheme and zero warnings.
    QObject* themeObj = window->property("theme").value<QObject*>();
    QVERIFY(themeObj);
    QQmlComponent panelComp(&engine, QUrl::fromLocalFile(
        QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("components/LinkPanel.qml"))));
    QVERIFY2(panelComp.isReady(), qPrintable(panelComp.errorString()));
    std::unique_ptr<QObject> panelObj(panelComp.createWithInitialProperties({
      {QStringLiteral("theme"), QVariant::fromValue(themeObj)}
    }));
    QVERIFY(panelObj != nullptr);

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "PhantomLink UI QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings across PhantomLink themes and viewports");
  }

  void testIndependentReleaseReadinessAuditRegressions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto writeWav = [](const QString& path, double seconds, double freqHz) -> bool {
      const int rate = 48000;
      const int frames = std::max(480, static_cast<int>(rate * seconds));
      QFile f(path);
      if (!f.open(QIODevice::WriteOnly)) return false;
      const quint32 dataBytes = static_cast<quint32>(frames * 2 * sizeof(qint16));
      const quint32 riffBytes = 36 + dataBytes;
      QDataStream s(&f);
      s.setByteOrder(QDataStream::LittleEndian);
      s.writeRawData("RIFF", 4);
      s << riffBytes;
      s.writeRawData("WAVEfmt ", 8);
      s << quint32(16) << quint16(1) << quint16(2) << quint32(rate)
        << quint32(rate * 4) << quint16(4) << quint16(16);
      s.writeRawData("data", 4);
      s << dataBytes;
      constexpr double kTwoPi = 6.28318530717958647692;
      const double beatSamples = rate * 60.0 / 126.0;
      for (int i = 0; i < frames; ++i) {
        const double beatPhase = std::fmod(static_cast<double>(i), beatSamples) / rate;
        const double kick = std::sin(kTwoPi * (55.0 + 115.0 * std::exp(-beatPhase * 36.0)) * beatPhase)
                            * std::exp(-beatPhase * 16.0) * 0.78;
        const double tone = std::sin(kTwoPi * freqHz * i / rate) * 0.16;
        const auto pcm = static_cast<qint16>(std::clamp(kick + tone, -0.95, 0.95) * 28000.0);
        s << pcm << pcm;
      }
      return f.flush();
    };
    const QString trackA = dir.filePath(QStringLiteral("Audit_Kick_126.wav"));
    const QString trackB = dir.filePath(QStringLiteral("Audit_Bass_126.wav"));
    QVERIFY(writeWav(trackA, 8.0, 220.0));
    QVERIFY(writeWav(trackB, 8.0, 180.0));

    auto studioStorage = std::make_unique<djfila::StudioBackend>();
    auto& studio = *studioStorage;
    struct RestoreTheme {
      QSettings& settings;
      const bool had = settings.contains(QStringLiteral("screen/theme"));
      const QVariant prior = settings.value(QStringLiteral("screen/theme"));
      ~RestoreTheme() {
        if (had) settings.setValue(QStringLiteral("screen/theme"), prior);
        else settings.remove(QStringLiteral("screen/theme"));
        settings.sync();
      }
    } restoreTheme{studio.settings_};
    studio.setScreenValue(QStringLiteral("theme"), QStringLiteral("spectre"));

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("studio"), &studio);
    engine.addImportPath(QStringLiteral(DJFILA_QML_STAGE_DIR));
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this, [&](const QList<QQmlError>& w) {
      warnings.append(w);
    });
    engine.load(QUrl::fromLocalFile(QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("AppRoot.qml"))));
    QVERIFY2(!engine.rootObjects().isEmpty(), "AppRoot.qml failed to load in final release-readiness audit test");
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    QVERIFY(window);
    window->setProperty("splashVisible", false);
    window->resize(1200, 780);
    window->show();
    QTest::qWait(60);

    auto findVisual = [](auto&& self, QQuickItem* root, const QString& name) -> QQuickItem* {
      if (!root) return nullptr;
      if (root->objectName() == name) return root;
      for (auto* child : root->childItems()) {
        if (auto* found = self(self, child, name)) return found;
      }
      return nullptr;
    };

    auto* live = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOriginalLive"));
    auto* prepareWs = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomPrepareWorkspace"));
    auto* outputMatrix = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOutputMatrix"));
    auto* fourDeck = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomFourDeckView"));
    auto* overview0 = findVisual(findVisual, window->contentItem(), QStringLiteral("phantomOverview0"));
    auto* libraryDrawer = window->findChild<QObject*>(QStringLiteral("phantomLibraryDrawer"));
    auto* historyDrawer = window->findChild<QObject*>(QStringLiteral("phantomLibraryHistoryDrawer"));
    auto* saveRuleDlg = window->findChild<QObject*>(QStringLiteral("phantomLibrarySaveRuleDialog"));
    auto* editDlg = window->findChild<QObject*>(QStringLiteral("phantomLibraryEditDialog"));
    auto* aboutDlg = window->findChild<QObject*>(QStringLiteral("phantomAboutDialog"));
    auto* recoveryDlg = window->findChild<QObject*>(QStringLiteral("phantomRecoveryDialog"));
    auto* recoveryCopyBtn = window->findChild<QObject*>(QStringLiteral("phantomRecoveryCopyButton"));
    auto* renameDlg = window->findChild<QObject*>(QStringLiteral("phantomRenameDialog"));
    auto* concertMicDlg = window->findChild<QObject*>(QStringLiteral("phantomConcertMicConfirmDialog"));
    auto* outputMicDlg = window->findChild<QObject*>(QStringLiteral("phantomOutputMicConfirmDialog"));
    auto* restoreAccessDlg = window->findChild<QObject*>(QStringLiteral("phantomRestoreAccessDialog"));
    QVERIFY(live && prepareWs && outputMatrix && fourDeck && overview0 &&
            libraryDrawer && historyDrawer && saveRuleDlg && editDlg && aboutDlg &&
            recoveryDlg && recoveryCopyBtn && renameDlg && concertMicDlg && outputMicDlg && restoreAccessDlg);

    // 1. Hidden workspaces must defer startup library refreshes and OS audio format probes.
    QCOMPARE(prepareWs->property("refreshCount").toInt(), 0);
    QCOMPARE(outputMatrix->property("channelProbeCount").toInt(), 0);

    // Opening Workspace 5 (Diagnostics) probes channel options once and caches unchanged devices.
    window->setProperty("activeWorkspace", 5);
    QTRY_COMPARE_WITH_TIMEOUT(outputMatrix->property("channelProbeCount").toInt(), 1, 1500);
    studio.perform({{"id", 0}, {"op", "tempo"}, {"value", 1.05}});
    QTest::qWait(450);
    QCOMPARE(outputMatrix->property("channelProbeCount").toInt(), 1);
    window->setProperty("activeWorkspace", 8);
    QTRY_VERIFY_WITH_TIMEOUT(prepareWs->property("refreshCount").toInt() > 0, 1500);
    window->setProperty("activeWorkspace", 0);
    QTest::qWait(40);

    // 2. Mobile/Android (touchMixer=true) overview spectral column caching: 0 rebuilds during playback.
    QSignalSpy loadedSpy(&studio, &djfila::StudioBackend::loaded);
    QVERIFY(studio.openTrack(0, trackA));
    QVERIFY(studio.openTrack(1, trackB));
    QTRY_VERIFY_WITH_TIMEOUT(loadedSpy.count() >= 2, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value(QStringLiteral("waveProvisional")).toBool() &&
                             !studio.deckTransportState(1).value(QStringLiteral("waveProvisional")).toBool() &&
                             !studio.deckTransportState(0).value(QStringLiteral("bpmPending")).toBool() &&
                             !studio.deckTransportState(1).value(QStringLiteral("bpmPending")).toBool(), 10000);

    QVERIFY(live->setProperty("touchMixer", true));
    window->resize(390, 844);
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    auto& io = studio.audioIo();
    io.startStream(256, 2);
    io.setRealtimeActive(true);
    std::atomic<bool> stopAudio{false};
    std::atomic<int> blocksPulled{0};
    std::thread audioPull([&] {
      while (!stopAudio.load(std::memory_order_relaxed)) {
        const QByteArray blk = io.read(256 * 2 * sizeof(float));
        if (blk.size() == static_cast<qsizetype>(256 * 2 * sizeof(float))) ++blocksPulled;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    });
    struct PullGuard {
      djfila::EngineAudioIoDevice& io;
      std::atomic<bool>& stop;
      std::thread& worker;
      bool done = false;
      void finish() {
        if (done) return;
        done = true;
        stop.store(true, std::memory_order_relaxed);
        if (worker.joinable()) worker.join();
        io.setRealtimeActive(false);
        io.stopStream();
      }
      ~PullGuard() { finish(); }
    } pullGuard{io, stopAudio, audioPull};

    QTest::qWait(120);
    const bool canvasReady = overview0->property("available").toBool();
    if (canvasReady) {
      QTRY_VERIFY_WITH_TIMEOUT(overview0->property("overviewBuildCount").toInt() > 0, 1500);
      const int mobileBuildsBefore = overview0->property("overviewBuildCount").toInt();
      QTest::qWait(260);
      QCOMPARE(overview0->property("overviewBuildCount").toInt(), mobileBuildsBefore);
    }
    QVERIFY(live->setProperty("touchMixer", false));

    // 3. Library hierarchical Android Back dismissal, safe-inset propagation & debounced numeric filters.
    window->setProperty("platformInsets", QVariantMap{{"top", 38}, {"bottom", 24}, {"left", 42}, {"right", 24}});
    window->resize(844, 390);
    QTest::qWait(40);
    QVERIFY(QMetaObject::invokeMethod(libraryDrawer, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(libraryDrawer->property("opened").toBool(), 1500);

    auto* bpmFilter = window->findChild<QObject*>(QStringLiteral("phantomLibraryBpmFilter"));
    QVERIFY(bpmFilter != nullptr);
    bpmFilter->setProperty("text", QStringLiteral("120"));
    QCOMPARE(libraryDrawer->property("appliedMinBpm").toString(), QString()); // debounced, not synchronous
    QTRY_COMPARE_WITH_TIMEOUT(libraryDrawer->property("appliedMinBpm").toString(), QStringLiteral("120"), 1000);
    bpmFilter->setProperty("text", QString());
    QCOMPARE(libraryDrawer->property("appliedMinBpm").toString(), QString()); // immediate clear

    QVERIFY(QMetaObject::invokeMethod(historyDrawer, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(historyDrawer->property("opened").toBool(), 1500);
    QCOMPARE(historyDrawer->property("y").toDouble(), libraryDrawer->property("y").toDouble());
    QCOMPARE(historyDrawer->property("leftPadding").toDouble(), libraryDrawer->property("leftPadding").toDouble());
    QCOMPARE(historyDrawer->property("rightPadding").toDouble(), libraryDrawer->property("rightPadding").toDouble());
    QVariant backRet;
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QCOMPARE(backRet.toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!historyDrawer->property("visible").toBool(), 1500);
    QVERIFY(libraryDrawer->property("visible").toBool()); // parent drawer stays open!

    QVERIFY(QMetaObject::invokeMethod(saveRuleDlg, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(saveRuleDlg->property("opened").toBool(), 1500);
    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QCOMPARE(backRet.toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!saveRuleDlg->property("visible").toBool(), 1500);
    QVERIFY(libraryDrawer->property("visible").toBool());

    QVERIFY(QMetaObject::invokeMethod(window, "handleBackNavigation", Q_RETURN_ARG(QVariant, backRet)));
    QCOMPARE(backRet.toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!libraryDrawer->property("visible").toBool(), 1500);

    // 4. About, Recovery & Secondary Dialogs fit cleanly on narrow portrait & short landscape with insets.
    for (const QSize& sz : {QSize(360, 640), QSize(844, 360), QSize(1200, 780)}) {
      window->resize(sz);
      QTest::qWait(30);
      const double safeW = window->property("safeWidth").toDouble();
      const double safeH = window->property("safeHeight").toDouble();
      for (QObject* dlg : {aboutDlg, recoveryDlg, renameDlg, saveRuleDlg, editDlg, concertMicDlg, outputMicDlg}) {
        QVERIFY(QMetaObject::invokeMethod(dlg, "open"));
        QTRY_VERIFY_WITH_TIMEOUT(dlg->property("opened").toBool(), 1500);
        QVERIFY(dlg->property("width").toDouble() <= window->width());
        QVERIFY(dlg->property("height").toDouble() <= window->height());
        if (dlg == aboutDlg) {
          QVERIFY(dlg->property("width").toDouble() <= safeW);
          QVERIFY(dlg->property("height").toDouble() <= safeH);
        }
        QVERIFY(QMetaObject::invokeMethod(dlg, "close"));
        QTRY_VERIFY_WITH_TIMEOUT(!dlg->property("opened").toBool(), 1500);
      }
    }
    window->setProperty("platformInsets", QVariantMap{{"top", 0}, {"bottom", 0}, {"left", 0}, {"right", 0}});

    // PhantomLink restoreAccessDialog must close automatically when switching away from Workspace 7.
    window->setProperty("activeWorkspace", 7);
    QTest::qWait(40);
    QVERIFY(QMetaObject::invokeMethod(restoreAccessDlg, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(restoreAccessDlg->property("opened").toBool(), 1500);
    window->setProperty("activeWorkspace", 0);
    QTRY_VERIFY_WITH_TIMEOUT(!restoreAccessDlg->property("visible").toBool(), 1500);

    // 5. FourDeckView adaptive idle polling & null-theme loopActive safety.
    pullGuard.finish();
    QVERIFY(blocksPulled.load() > 15);
    studio.perform({{"id", 0}, {"op", "play"}, {"value", 0}});
    studio.perform({{"id", 1}, {"op", "play"}, {"value", 0}});
    QTRY_VERIFY_WITH_TIMEOUT(!studio.deckTransportState(0).value(QStringLiteral("playing")).toBool() &&
                             !studio.deckTransportState(1).value(QStringLiteral("playing")).toBool(), 1500);

    window->resize(390, 844);
    window->setProperty("activeWorkspace", 6);
    QTRY_COMPARE_WITH_TIMEOUT(fourDeck->property("fastPoll").toBool(), false, 1500);
    const int idlePollsBefore = fourDeck->property("pollCount").toInt();
    QTest::qWait(550);
    const int idlePollsDelta = fourDeck->property("pollCount").toInt() - idlePollsBefore;
    QVERIFY2(idlePollsDelta <= 5, qPrintable(QStringLiteral("Expected throttled idle polling (<=5), got %1").arg(idlePollsDelta)));

    // Enable loop and vertical 4-column mode on narrow portrait phone + standalone theme:null check.
    studio.perform({{"id", 0}, {"op", "loop"}, {"k", 4}});
    fourDeck->setProperty("vertical", true);
    QTest::qWait(60);
    QQmlComponent fourComp(&engine, QUrl::fromLocalFile(
        QDir(QStringLiteral(DJFILA_QML_STAGE_DIR)).filePath(QStringLiteral("FourDeckView.qml"))));
    QVERIFY2(fourComp.isReady(), qPrintable(fourComp.errorString()));
    std::unique_ptr<QObject> nullThemeFour(fourComp.create());
    QVERIFY(nullThemeFour != nullptr);

    if (!warnings.isEmpty()) {
      for (const auto& w : warnings) qWarning() << "ReleaseReadinessFinalAudit QML warning:" << w.toString();
    }
    QVERIFY2(warnings.isEmpty(), "Expected zero QML warnings across release-readiness final audit regressions");
  }

};

QTEST_MAIN(DjFilaQtIntegrationTests)
#include "qt_integration_tests.moc"



