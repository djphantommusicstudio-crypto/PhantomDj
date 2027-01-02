#include <sqlite3.h>
#include <memory> // Heavy native engine fixtures must not exhaust the Windows thread stack.
#include "phantom_link.hpp"
#include "studio_backend.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QTimer>
#include <QElapsedTimer>
#if defined(Q_OS_UNIX) && !defined(Q_OS_ANDROID)
#include <signal.h>
#endif
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>

class PhantomLinkTests : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(
        QStringLiteral("PhantomLinkTest-%1").arg(QCoreApplication::applicationPid()));
  }

  void init() {
    QCoreApplication::setApplicationName(
        QStringLiteral("PhantomLinkTest-%1-%2")
            .arg(QCoreApplication::applicationPid())
            .arg(QTest::currentTestFunction()));
  }

  void testPairingSecurityRateLimitAndRevocation() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    QVERIFY(host.loadDemoTracks());
    // Load Deck C with real audio so authoritative readiness guard allows Controller 2 playback
    std::vector<float> deckCBuf(48000, 0.25f);
    host.audioEngine().loadDeckBuffer(2, deckCBuf, deckCBuf, 124.0f);
    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("PHANTOM Booth"), 0, false);

    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const auto st = host.linkState();
    const auto pairing = host.linkPairingInfo();
    const int port = st.value("tcpPort").toInt();
    const QString pin = pairing.value("pin").toString();
    const QString uri = pairing.value("uri").toString();
    const QString hostFp = st.value("fingerprint").toString();

    QCOMPARE(pin.size(), 6);
    QVERIFY(pairing.value("qrSize").toInt() >= 29);
    const auto parsed = djfila::PhantomLinkService::parseQrUri(uri);
    QCOMPARE(parsed.value("port").toInt(), port);
    QCOMPARE(parsed.value("pin").toString(), pin);
    QCOMPARE(parsed.value("fp").toString(), hostFp);

    // 1. Host fingerprint mismatch MUST abort connection cleanly
    djfila::PhantomLinkService badFpClient(tmp.filePath("badfp.sqlite"), QStringLiteral("BadFpPhone"));
    QSignalSpy badFpNotice(&badFpClient, &djfila::PhantomLinkService::linkNotice);
    badFpClient.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin,
                              QStringLiteral("FFFF-FFFF-FFFF-FFFF"), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!badFpNotice.isEmpty(), 3000);
    QVERIFY(badFpNotice.first().first().toString().contains(QStringLiteral("mismatch"), Qt::CaseInsensitive));
    QVERIFY(host.linkConnectedControllers().isEmpty());

    // 2. Invalid PIN rate limiting (5 failures -> 60s lockout)
    djfila::PhantomLinkService bruteClient(tmp.filePath("brute.sqlite"), QStringLiteral("BrutePhone"));
    QSignalSpy bruteNotice(&bruteClient, &djfila::PhantomLinkService::linkNotice);
    const QString wrongPin = (pin == QStringLiteral("000000")) ? QStringLiteral("999999") : QStringLiteral("000000");
    bool sawRateLimited = false;
    for (int attempt = 0; attempt < 6; ++attempt) {
      const int prevCount = bruteNotice.count();
      bruteClient.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), wrongPin, hostFp, 1);
      QTRY_VERIFY_WITH_TIMEOUT(bruteNotice.count() > prevCount, 3000);
      const QString msg = bruteNotice.last().first().toString();
      if (msg.contains(QStringLiteral("RATE_LIMITED"))) {
        sawRateLimited = true;
        break;
      }
    }
    QVERIFY2(sawRateLimited, "Expected RATE_LIMITED lockout after 5 invalid PIN attempts");

    // 3. Valid pairing from fresh host (so rate limiter table is clean) + trusted revocation
    auto host2Storage = std::make_unique<djfila::StudioBackend>();
    auto& host2 = *host2Storage;
    QVERIFY(host2.loadDemoTracks());
    host2.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                        QStringLiteral("PHANTOM Main"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host2.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port2 = host2.linkState().value("tcpPort").toInt();
    const QString pin2 = host2.linkPairingInfo().value("pin").toString();
    const QString fp2 = host2.linkState().value("fingerprint").toString();

    djfila::PhantomLinkService goodClient(tmp.filePath("good.sqlite"), QStringLiteral("PixelDJ"));
    goodClient.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port2), pin2, fp2, 1);
    QTRY_COMPARE_WITH_TIMEOUT(goodClient.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 4000);
    QTRY_COMPARE_WITH_TIMEOUT(host2.linkConnectedControllers().size(), 1, 3000);

    const QString clientDevId = host2.linkConnectedControllers().first().toMap().value("deviceId").toString();
    QVERIFY(!clientDevId.isEmpty());

    // Revoke access -> disconnects immediately and blocks future reconnects
    QSignalSpy revokedNotice(&goodClient, &djfila::PhantomLinkService::linkNotice);
    host2.linkRevokeDevice(clientDevId);
    QTRY_COMPARE_WITH_TIMEOUT(host2.linkConnectedControllers().size(), 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(!revokedNotice.isEmpty(), 3000);

    const int beforeRetry = revokedNotice.count();
    goodClient.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port2), pin2, fp2, 1);
    QTRY_VERIFY_WITH_TIMEOUT(revokedNotice.count() > beforeRetry, 3000);
    QVERIFY(revokedNotice.last().first().toString().contains(QStringLiteral("REVOKED")));
    QCOMPARE(host2.linkConnectedControllers().size(), 0);
  }

  void testRestoredDeviceRequiresFreshPinAndLocalApproval() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString hostDb=tmp.filePath(QStringLiteral("restore-host.sqlite"));
    auto host=std::make_unique<djfila::PhantomLinkService>(hostDb,QStringLiteral("Restore Host"));
    djfila::PhantomLinkService phone(tmp.filePath(QStringLiteral("restore-phone.sqlite")),QStringLiteral("Phone"));
    auto startHost=[&] { host->startHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),QStringLiteral("Restore"),0,false); };
    auto connectPhone=[&](const QString& pin) {
      phone.connectManual(QStringLiteral("127.0.0.1"),quint16(host->status().value("tcpPort").toUInt()),pin,host->status().value("fingerprint").toString(),1);
    };
    startHost();
    QTRY_VERIFY_WITH_TIMEOUT(host->status().value("tcpPort").toInt()>0,3000);
    connectPhone(host->pairingInfo().value("pin").toString());
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),1,4000);
    const QString id=host->connectedControllers().first().toMap().value("deviceId").toString();
    QVERIFY(!id.isEmpty());
    host->revokeDevice(id);
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),0,3000);
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().isEmpty() && host->trustedDevices().first().toMap().value("revoked").toBool(),3000);
    host->restoreDevice(id);
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().isEmpty() && host->trustedDevices().first().toMap().value("restorePending").toBool(),3000);
    QCOMPARE(host->trustedDevices().first().toMap().value("deckMask").toInt(),0);
    QVERIFY(!host->trustedDevices().first().toMap().value("allowMixer").toBool());
    // Persist an approval-required state across host restart; it is still revoked
    // for automatic trust and no old rights remain.
    host.reset();
    host=std::make_unique<djfila::PhantomLinkService>(hostDb,QStringLiteral("Restore Host"));
    startHost();
    QTRY_VERIFY_WITH_TIMEOUT(host->status().value("tcpPort").toInt()>0,3000);
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().isEmpty() && host->trustedDevices().first().toMap().value("restorePending").toBool(),3000);
    QSignalSpy notices(&phone,&djfila::PhantomLinkService::linkNotice);
    connectPhone(QString());
    QTRY_VERIFY_WITH_TIMEOUT(!notices.isEmpty() && notices.last().first().toString().contains(QStringLiteral("BAD_PIN")),3000);
    QCOMPARE(host->connectedControllers().size(),0);
    QCOMPARE(host->pendingApprovals().size(),0);
    connectPhone(host->pairingInfo().value("pin").toString());
    QTRY_COMPARE_WITH_TIMEOUT(host->pendingApprovals().size(),1,4000);
    QCOMPARE(host->connectedControllers().size(),0);
    host->approvePending(id,1,false,false,false);
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),1,4000);
    const auto grants=host->connectedControllers().first().toMap();
    QCOMPARE(grants.value("deckMask").toInt(),1);
    QVERIFY(!grants.value("allowMixer").toBool() && !grants.value("allowLibrary").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().first().toMap().value("revoked").toBool(),3000);
    QVERIFY(!host->trustedDevices().first().toMap().value("restorePending").toBool());
  }

  void testRevocationPersistsThroughDatabaseWriteFailure() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString hostDb=tmp.filePath(QStringLiteral("revoke-host.sqlite"));
    auto host=std::make_unique<djfila::PhantomLinkService>(hostDb,QStringLiteral("Revocation Host"));
    djfila::PhantomLinkService phone(tmp.filePath(QStringLiteral("revoke-phone.sqlite")),QStringLiteral("Phone"));
    auto start=[&]{host->startHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),QStringLiteral("Revoke"),0,false);};
    auto connectPhone=[&]{
      phone.connectManual(QStringLiteral("127.0.0.1"),quint16(host->status().value("tcpPort").toUInt()),
                           host->pairingInfo().value("pin").toString(),host->status().value("fingerprint").toString(),1);
    };
    start();
    QTRY_VERIFY_WITH_TIMEOUT(host->status().value("tcpPort").toInt()>0,3000);
    connectPhone();
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),1,4000);
    const QString id=host->connectedControllers().first().toMap().value("deviceId").toString();
    QVERIFY(!id.isEmpty());
    // Local test fixture: a deterministic SQLite write failure, independent
    // of platform permissions or timing of a concurrent transaction.
    sqlite3* db=nullptr;
    const int opened=sqlite3_open(hostDb.toUtf8().constData(),&db);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> close(db,sqlite3_close);
    QCOMPARE(opened,SQLITE_OK);
    sqlite3_busy_timeout(db,1000);
    QCOMPARE(sqlite3_exec(db,"CREATE TRIGGER test_revoke_failure BEFORE INSERT ON phantom_link_trusted_v1 "
                            "WHEN NEW.revoked=1 BEGIN SELECT RAISE(ABORT,'simulated storage error'); END;",
                            nullptr,nullptr,nullptr),SQLITE_OK);
    host->revokeDevice(id);
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),0,3000);
    QTRY_VERIFY_WITH_TIMEOUT(host->status().value("revocationSavePending").toBool() && !host->status().value("revocationNotDurable").toBool(),3000);
    QVERIFY(host->trustedDevices().first().toMap().value("revoked").toBool());
    QVERIFY(host->trustedDevices().first().toMap().value("revocationDurable").toBool());
    // Even before recovery of the database, the durable local safety record
    // survives rehosting and keeps the controller blocked.
    host.reset();
    host=std::make_unique<djfila::PhantomLinkService>(hostDb,QStringLiteral("Revocation Host"));
    start();
    QTRY_VERIFY_WITH_TIMEOUT(host->status().value("tcpPort").toInt()>0,3000);
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().isEmpty()&&host->trustedDevices().first().toMap().value("revoked").toBool(),3000);
    QSignalSpy notice(&phone,&djfila::PhantomLinkService::linkNotice);
    connectPhone();
    QTRY_VERIFY_WITH_TIMEOUT(!notice.isEmpty()&&notice.last().first().toString().contains(QStringLiteral("REVOKED")),3000);
    QCOMPARE(host->connectedControllers().size(),0);
    host->restoreDevice(id); // cannot erase safety record while database write is pending
    QTRY_VERIFY_WITH_TIMEOUT(!host->trustedDevices().first().toMap().value("restorePending").toBool(),1000);
    QCOMPARE(sqlite3_exec(db,"DROP TRIGGER test_revoke_failure",nullptr,nullptr,nullptr),SQLITE_OK);
    QTRY_VERIFY_WITH_TIMEOUT(!host->status().value("revocationSavePending").toBool(),4000);
    host->restoreDevice(id);
    QTRY_VERIFY_WITH_TIMEOUT(host->trustedDevices().first().toMap().value("restorePending").toBool(),3000);
    connectPhone();
    QTRY_COMPARE_WITH_TIMEOUT(host->pendingApprovals().size(),1,4000);
    QCOMPARE(host->connectedControllers().size(),0);
    host->approvePending(id,1,false,false,false);
    QTRY_COMPARE_WITH_TIMEOUT(host->connectedControllers().size(),1,4000);
    QVERIFY(!host->trustedDevices().first().toMap().value("revoked").toBool());
  }

  void testExplicitApprovalAndCollaborativeOwnership() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    QVERIFY(host.loadDemoTracks());
    // Load Deck C with real audio so authoritative readiness guard allows Controller 2 playback
    std::vector<float> deckCBuf(48000, 0.25f);
    host.audioEngine().loadDeckBuffer(2, deckCBuf, deckCBuf, 124.0f);
    // Start in Collaborative mode with explicit host approval required
    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::Collaborative),
                       QStringLiteral("PHANTOM Collab"), 0, true);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port = host.linkState().value("tcpPort").toInt();
    const QString pin = host.linkPairingInfo().value("pin").toString();
    const QString fp = host.linkState().value("fingerprint").toString();

    djfila::PhantomLinkService c1(tmp.filePath("c1.sqlite"), QStringLiteral("Controller-AB"));
    djfila::PhantomLinkService c2(tmp.filePath("c2.sqlite"), QStringLiteral("Controller-CD"));

    c1.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 3);
    QTRY_COMPARE_WITH_TIMEOUT(host.linkPendingApprovals().size(), 1, 3000);
    const QString id1 = host.linkPendingApprovals().first().toMap().value("deviceId").toString();
    // Approve Controller 1 for Decks A & B (mask 0x03)
    host.linkApprovePending(id1, 0x03, true, true, false);
    QTRY_COMPARE_WITH_TIMEOUT(c1.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);

    c2.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 3);
    QTRY_COMPARE_WITH_TIMEOUT(host.linkPendingApprovals().size(), 1, 3000);
    const QString id2 = host.linkPendingApprovals().first().toMap().value("deviceId").toString();
    // Approve Controller 2 for Decks C & D (mask 0x0C)
    host.linkApprovePending(id2, 0x0C, false, true, false);
    QTRY_COMPARE_WITH_TIMEOUT(c2.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    QCOMPARE(host.linkConnectedControllers().size(), 2);

    // Controller 1 starts Deck A (owned) -> succeeds
    c1.sendCommand({{"id", 0}, {"op", "play"}, {"value", 1}});
    QTRY_VERIFY_WITH_TIMEOUT(host.state(0).value("playing").toBool(), 2000);

    // Controller 2 tries to stop Deck A (owned by Controller 1!) -> MUST be rejected
    QSignalSpy c2Err(&c2, &djfila::PhantomLinkService::linkNotice);
    c2.sendCommand({{"id", 0}, {"op", "play"}, {"value", 0}});
    QTRY_VERIFY_WITH_TIMEOUT(!c2Err.isEmpty(), 2000);
    QVERIFY(c2Err.last().first().toString().contains(QStringLiteral("ERR_DECK_OWNED")));
    QVERIFY(host.state(0).value("playing").toBool()); // Uninterrupted!

    // Controller 2 starts Deck C (its assigned deck) -> succeeds
    c2.sendCommand({{"id", 2}, {"op", "play"}, {"value", 1}});
    QTRY_VERIFY_WITH_TIMEOUT(host.state(2).value("playing").toBool(), 2000);

    // Controller 2 tries mixer crossfade when allowMixer == false -> MUST be rejected
    const int errBefore = c2Err.count();
    c2.sendCommand({{"id", 4}, {"op", "level"}, {"k", 0}, {"value", 0.9}});
    QTRY_VERIFY_WITH_TIMEOUT(c2Err.count() > errBefore, 2000);
    QVERIFY(c2Err.last().first().toString().contains(QStringLiteral("ERR_MIXER_DENIED")));
    QVERIFY(std::abs(host.value(0) - 0.5) < 1e-4);

    // An authorized mixer client cannot spoof a global id to edit an unowned deck.
    QSignalSpy c1Err(&c1, &djfila::PhantomLinkService::linkNotice);
    const double oldDeckC = host.value(10);
    c1.sendCommand({{"id", 4}, {"op", "level"}, {"k", 10}, {"value", 0.1}});
    QTRY_VERIFY_WITH_TIMEOUT(!c1Err.isEmpty(), 2000);
    QVERIFY(c1Err.last().first().toString().contains(QStringLiteral("ERR_DECK_OWNED")));
    QCOMPARE(host.value(10), oldDeckC);

    // Disconnecting Controller 1 leaves Controller 2 operational and Deck A still playing!
    c1.stopSession();
    QTRY_COMPARE_WITH_TIMEOUT(host.linkConnectedControllers().size(), 1, 3000);
    QVERIFY(host.state(0).value("playing").toBool());
    c2.sendCommand({{"id", 2}, {"op", "play"}, {"value", 0}});
    QTRY_VERIFY_WITH_TIMEOUT(!host.state(2).value("playing").toBool(), 2000);
  }

  void testJogScratchSlipStaleRejectionAndDisconnectSafety() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    QVERIFY(host.loadDemoTracks());
    // Load Deck C with real audio so authoritative readiness guard allows Controller 2 playback
    std::vector<float> deckCBuf(48000, 0.25f);
    host.audioEngine().loadDeckBuffer(2, deckCBuf, deckCBuf, 124.0f);
    host.perform({{"id", 0}, {"op", "slip"}, {"value", 1}});
    host.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(0).value("slipMode").toBool());

    auto& io = host.audioIo();
    io.startStream(256, 2);

    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("PHANTOM Scratch"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port = host.linkState().value("tcpPort").toInt();
    const QString pin = host.linkPairingInfo().value("pin").toString();
    const QString fp = host.linkState().value("fingerprint").toString();

    djfila::PhantomLinkService client(tmp.filePath("scratch.sqlite"), QStringLiteral("ScratchPhone"));
    client.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);

    // Advance playhead slightly so reverse scratching moves cleanly backward
    host.audioEngine().deck(0).playhead = 48000.0;
    const double startFrame = host.audioEngine().deck(0).playhead;

    // Send timestamped reverse scratch gesture (ts = 200000)
    client.sendJogEvent(0, true, -2.0, 0.0, 200000);
    QTRY_VERIFY_WITH_TIMEOUT(host.audioEngine().deck(0).scratching, 2000);
    QVERIFY(std::abs(host.audioEngine().deck(0).scratchVelocity - (-2.0f)) < 1e-4f);

    // Render 4 audio blocks while scratching backward -> actual native playhead MUST move backward!
    for (int i = 0; i < 4; ++i) {
      const QByteArray blk = io.read(256 * 2 * sizeof(float));
      QCOMPARE(blk.size(), static_cast<qsizetype>(256 * 2 * sizeof(float)));
    }
    QVERIFY2(host.audioEngine().deck(0).playhead < startFrame,
             "Expected real native reverse playhead movement during scratch");

    // Stale out-of-order gesture (ts = 100000 < 200000) MUST be ignored!
    client.sendJogEvent(0, true, 3.0, 0.0, 100000);
    QTest::qWait(80);
    QVERIFY(std::abs(host.audioEngine().deck(0).scratchVelocity - (-2.0f)) < 1e-4f);

    // A genuine stationary held platter periodically sends zero velocity.
    // It remains touched beyond a watchdog cycle without moving the playhead.
    for (int i = 0; i < 24; ++i) {
      client.sendJogEvent(0, true, 0.0, 0.0);
      QTest::qWait(30);
      QVERIFY(host.audioEngine().deck(0).scratching);
    }
    QVERIFY(std::abs(host.audioEngine().deck(0).scratchVelocity) < 1e-4f);
    // A dropped release (or stalled controller) still releases through the
    // host watchdog, without stopping host playback or disconnecting the peer.
    QTRY_VERIFY_WITH_TIMEOUT(!host.audioEngine().deck(0).scratching, 1500);
    QVERIFY(host.state(0).value("playing").toBool());
    QCOMPARE(client.status().value("state").toInt(), static_cast<int>(djfila::LinkConnectionState::Connected));
    client.sendJogEvent(0, true, -1.0, 0.0);
    QTRY_VERIFY_WITH_TIMEOUT(host.audioEngine().deck(0).scratching, 500);

    // Abrupt disconnect mid-scratch -> host MUST safely release scratch & keep playback alive!
    client.stopSession();
    QTRY_VERIFY_WITH_TIMEOUT(!host.audioEngine().deck(0).scratching, 2000);
    QVERIFY(host.state(0).value("playing").toBool());
    QCOMPARE(io.editConflicts.load(), quint64(0));

    // Reconnect using saved trusted Ed25519 identity with empty PIN -> zero-PIN reconnect works!
    client.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), QString(), fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);

    io.stopStream();
  }

  void testHostAudioContinuesWhenControllerSleepsOrDies() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    // Deterministic non-copyrighted fixture, no OS sink or media dependency.
    std::vector<float> signal(48000 * 30);
    for (std::size_t i=0; i<signal.size(); ++i)
      signal[i]=0.2f*std::sin(6.283185307179586*220.0*double(i)/48000.0);
    for (int d=0; d<2; ++d) {
      host.audioEngine().loadDeckBuffer(d, signal, signal, 124.f);
      host.perform({{"id",d},{"op","play"},{"value",1}});
      QVERIFY(host.state(d).value("playing").toBool());
    }
    auto& io=host.audioIo();
    io.startStream(256,2);
    host.linkStartHost(1, QStringLiteral("Continuity"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt()>0, 3000);
    const auto port=host.linkState().value("tcpPort").toInt();
    const auto pin=host.linkPairingInfo().value("pin").toString();
    const auto fp=host.linkState().value("fingerprint").toString();
    djfila::PhantomLinkService survivor(tmp.filePath("survivor.sqlite"), QStringLiteral("Survivor"));
    survivor.connectManual("127.0.0.1",quint16(port),pin,fp,1);
    QTRY_COMPARE_WITH_TIMEOUT(survivor.status().value("state").toInt(),4,3000);

    QProcess sleepy;
    // Scope cleanup runs on any QtTest assertion failure, including SIGSTOP.
    struct KillPeer { QProcess& p; ~KillPeer() { if (p.state()!=QProcess::NotRunning) { p.kill(); p.waitForFinished(3000); } } } cleanup{sleepy};
    const auto peerDb=tmp.filePath("sleepy.sqlite");
    sleepy.start(QCoreApplication::applicationFilePath(),
       {"--phantom-link-peer",peerDb,QString::number(port),pin,fp});
    QVERIFY(sleepy.waitForStarted(3000));
    QTRY_COMPARE_WITH_TIMEOUT(host.linkConnectedControllers().size(),2,4000);
    QTRY_VERIFY_WITH_TIMEOUT(host.audioEngine().deck(0).scratching,2000);
    // The helper sends a tempo command and holds Deck A at zero velocity.
    auto render=[&] {
      const QByteArray blk=io.read(256*2*sizeof(float));
      if (blk.size()!=256*2*sizeof(float)) return false;
      for (int k=0;k<blk.size();k+=sizeof(float)) {
        float v;
        std::memcpy(&v,blk.constData()+k,sizeof(float));
        if (std::abs(v)>1e-5f) return true;
      }
      return false;
    };
    auto lastB=host.audioEngine().deck(1).playhead;
#if defined(Q_OS_UNIX) && !defined(Q_OS_ANDROID)
    // SIGSTOP leaves sockets open, exactly exercising heartbeat expiry
    // rather than a clean TCP disconnect.
    QCOMPARE(::kill(static_cast<pid_t>(sleepy.processId()), SIGSTOP),0);
    QElapsedTimer timer; timer.start();
    while (timer.elapsed()<6200 && host.linkConnectedControllers().size()==2) {
      QVERIFY(render());
      QVERIFY(host.state(1).value("playing").toBool());
      QVERIFY(host.audioEngine().deck(1).playhead>lastB);
      lastB=host.audioEngine().deck(1).playhead;
      QTest::qWait(80);
      if (timer.elapsed()>400) QVERIFY(!host.audioEngine().deck(0).scratching);
    }
    QCOMPARE(host.linkConnectedControllers().size(),1);
#else
    // Windows can verify hard process termination (no disconnect message).
    sleepy.kill();
    QVERIFY(sleepy.waitForFinished(3000));
    QTRY_COMPARE_WITH_TIMEOUT(host.linkConnectedControllers().size(),1,5000);
#endif
    sleepy.kill();
    if (sleepy.state()!=QProcess::NotRunning) QVERIFY(sleepy.waitForFinished(3000));
    QVERIFY(render());
    QVERIFY(!host.audioEngine().deck(0).scratching);
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());
    QVERIFY(host.audioEngine().deck(1).playhead>lastB);
    const auto lastA=host.audioEngine().deck(0).playhead;
    for (int i=0;i<8;++i) QVERIFY(render());
    QVERIFY(host.audioEngine().deck(0).playhead>lastA);
    QCOMPARE(survivor.status().value("state").toInt(),4);

    // A fresh session reuses the authenticated identity, not old commands.
    djfila::PhantomLinkService reconnect(peerDb, QStringLiteral("Sleepy"));
    reconnect.connectManual("127.0.0.1",quint16(port),QString(),fp,1);
    QTRY_COMPARE_WITH_TIMEOUT(reconnect.status().value("state").toInt(),4,3000);
    QTRY_VERIFY_WITH_TIMEOUT(reconnect.remoteSessionState().value("kind").toString()==QStringLiteral("snapshot"),3000);
    QVERIFY(!host.audioEngine().deck(0).scratching);
    // Unknown platform lifecycle/microphone events cannot stop host decks.
    reconnect.sendCommand({{"op","audioFocusLost"},{"id",0},{"value",0}});
    reconnect.sendCommand({{"op","micMute"},{"id",0},{"value",1}});
    QTest::qWait(150);
    QVERIFY(render());
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());
    reconnect.stopSession();
    QTRY_COMPARE_WITH_TIMEOUT(host.linkConnectedControllers().size(),1,3000);
    QVERIFY(render());
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());
    QCOMPARE(io.editConflicts.load(),quint64(0));
    io.stopStream();
  }

  void testOriginalLiveControllerSnapshotAndNoLocalFallback() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    djfila::PhantomLinkService host(tmp.filePath("snapshot-host.sqlite"), QStringLiteral("Host"));
    host.startHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController), QStringLiteral("Host"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.status().value("tcpPort").toInt() > 0, 3000);
    QVariantList decks{QVariantMap{{"name","Host Track A"},{"frame",0},{"wave","123"},{"count",48000},{"rate",48000}},
                       QVariantMap{{"name","Host Track B"},{"frame",0},{"wave","234"},{"count",48000},{"rate",48000}}};
    host.publishHostStateSnapshot({{"kind","snapshot"},{"decks",decks},{"mixer",QVariantList{0.5,0.8,0.85,1.0}}});

    auto clientStorage = std::make_unique<djfila::StudioBackend>();
    auto& client = *clientStorage;
    QVERIFY(client.loadDemoTracks());
    client.linkConnectManual(QStringLiteral("127.0.0.1"), host.status().value("tcpPort").toInt(),
        host.pairingInfo().value("pin").toString(), host.status().value("fingerprint").toString(), 1);
    QCOMPARE(client.linkState().value("role").toString(), QStringLiteral("client"));
    // Pairing must not accidentally start a local demo track.
    client.perform({{"id",0},{"op","play"},{"value",1}});
    QVERIFY(!client.state(0).value("playing").toBool());
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("state").toInt(), 4, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(client.linkRemoteState().value("kind").toString() == QStringLiteral("snapshot"), 4000);

    QSignalSpy hostCommands(&host, &djfila::PhantomLinkService::hostRemoteCommand);
    client.perform({{"id",0},{"op","play"},{"value",1}});
    client.perform({{"id",1},{"op","play"},{"value",1}});
    QTRY_COMPARE_WITH_TIMEOUT(hostCommands.count(), 2, 3000);
    QVERIFY(!client.state(0).value("playing").toBool());
    QVERIFY(!client.state(1).value("playing").toBool());

    host.publishHostStateDelta({{"kind","delta"},
      {"decks",QVariantList{QVariantMap{{"id",0},{"frame",1234},{"playing",true}}}},
      {"crossfade",0.25}});
    QTRY_COMPARE_WITH_TIMEOUT(client.linkRemoteState().value("decks").toList().value(0).toMap().value("frame").toInt(), 1234, 3000);
    auto merged = client.linkRemoteState();
    QCOMPARE(merged.value("decks").toList().value(0).toMap().value("wave").toString(), QStringLiteral("123"));
    QCOMPARE(merged.value("decks").toList().value(1).toMap().value("name").toString(), QStringLiteral("Host Track B"));
    QCOMPARE(merged.value("mixer").toList().value(0).toDouble(), 0.25);

    const QString controller = host.connectedControllers().first().toMap().value("deviceId").toString();
    host.setControllerAssignment(controller, 1, false, false, false);
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("deckMask").toInt(), 1, 3000);
    client.perform({{"id",1},{"op","play"},{"value",0}});
    client.perform({{"id",4},{"op","level"},{"k",0},{"value",0.9}});
    QTest::qWait(100);
    QCOMPARE(hostCommands.count(), 2);
    host.disconnectController(controller);
    QTRY_VERIFY_WITH_TIMEOUT(client.linkState().value("state").toInt()!=4, 3000);
    client.perform({{"id",0},{"op","play"},{"value",1}});
    client.action(1, 1);
    QVERIFY(!client.state(0).value("playing").toBool());
    QVERIFY(!client.state(1).value("playing").toBool());
    QVERIFY(client.linkRemoteState().isEmpty());

    client.linkStopSession();
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("role").toString(),QStringLiteral("standalone"),3000);
    client.perform({{"id",0},{"op","play"},{"value",1}});
    QVERIFY(client.state(0).value("playing").toBool());
  }

  void testAuthorizedLibraryBrowseTransferRefusalAndLoopbackLatency() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString musicDir = tmp.filePath("music");
    QVERIFY(QDir().mkpath(musicDir));
    const QString wavPath = QDir(musicDir).filePath("phantom_fixture.wav");
    QCOMPARE(QProcess::execute(QStringLiteral("ffmpeg"),
                               {QStringLiteral("-nostdin"), QStringLiteral("-v"), QStringLiteral("error"),
                                QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                                QStringLiteral("sine=frequency=330:duration=2:sample_rate=48000"), wavPath}),
             0);

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    QSignalSpy scanSpy(&host, &djfila::StudioBackend::catalogChanged);
    host.scanFolder(QUrl::fromLocalFile(musicDir));
    QTRY_VERIFY_WITH_TIMEOUT(scanSpy.count() >= 1 && !host.libraryEntries().isEmpty(), 5000);

    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("PHANTOM LibHost"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port = host.linkState().value("tcpPort").toInt();
    const QString pin = host.linkPairingInfo().value("pin").toString();
    const QString fp = host.linkState().value("fingerprint").toString();

    djfila::PhantomLinkService client(tmp.filePath("libclient.sqlite"), QStringLiteral("LibPhone"));
    client.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);

    // 1. Authorized library browse
    QSignalSpy libSpy(&client, &djfila::PhantomLinkService::remoteLibraryReceived);
    client.requestLibraryBrowse(QStringLiteral("phantom_fixture"), 0, 20);
    QTRY_VERIFY_WITH_TIMEOUT(!libSpy.isEmpty(), 3000);
    const auto items = libSpy.first().at(0).toList();
    QCOMPARE(items.size(), 1);
    const QString catalogPath = items.first().toMap().value("path").toString();
    QVERIFY(catalogPath.endsWith(QStringLiteral("phantom_fixture.wav")));

    // 2. Remote track load onto Host Deck B
    QSignalSpy loadedSpy(&host, &djfila::StudioBackend::loaded);
    client.requestTrackLoad(1, catalogPath);
    QTRY_VERIFY_WITH_TIMEOUT(!loadedSpy.isEmpty(), 8000);
    QCOMPARE(loadedSpy.first().at(0).toInt(), 1);

    // 3. The legacy two-second synthetic WAV transfer used to succeed.
    // Containment: no download is advertised or attempted until checked,
    // atomic user-selected destinations and bounded streaming are verified.
    QSignalSpy noticeSpy(&client, &djfila::PhantomLinkService::linkNotice);
    QSignalSpy xferSpy(&client, &djfila::PhantomLinkService::transferCompleted);
    const QString dest=tmp.filePath("dl");
    client.requestTrackTransfer(QStringLiteral("/not-in-catalog.wav"), dest);
    QTRY_COMPARE_WITH_TIMEOUT(xferSpy.count(), 1, 3000);
    QVERIFY(!xferSpy.last().at(2).toBool());
    QVERIFY(xferSpy.last().at(0).toString().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!noticeSpy.isEmpty(), 3000);
    QVERIFY(noticeSpy.last().first().toString().contains(QStringLiteral("TRANSFER_DENIED")));
    QVERIFY(!QFileInfo::exists(dest));

    // A legacy grant attempt cannot enable transfer on either peer.
    const QString clientId=host.linkConnectedControllers().first().toMap().value("deviceId").toString();
    host.linkAssignController(clientId,0x0F,true,true,true);
    QTRY_VERIFY_WITH_TIMEOUT(!host.linkConnectedControllers().first().toMap().value("allowTransfer").toBool(),3000);
    QTRY_VERIFY_WITH_TIMEOUT(client.status().contains("transferAvailable"),3000);
    QVERIFY(!client.status().value("transferAvailable").toBool());
    QVERIFY(!client.status().value("allowTransfer").toBool());
    client.requestTrackTransfer(catalogPath,dest);
    QTRY_COMPARE_WITH_TIMEOUT(xferSpy.count(),2,3000);
    QVERIFY(!xferSpy.last().at(2).toBool());
    QVERIFY(!QFileInfo::exists(dest));
    // A default (empty) destination must not silently fall back to temp.
    client.requestTrackTransfer(catalogPath,QString());
    QTRY_COMPARE_WITH_TIMEOUT(xferSpy.count(),3,3000);
    QVERIFY(!xferSpy.last().at(2).toBool());
    QCOMPARE(client.status().value("state").toInt(),
            static_cast<int>(djfila::LinkConnectionState::Connected));
    QVERIFY(QFileInfo::exists(wavPath));

    // 4. Loopback latency & sustained control telemetry measurement
    auto& io = host.audioIo();
    io.startStream(256, 2);
    for (int i = 0; i < 60; ++i) {
      client.sendContinuousControl({{"op", "level"}, {"id", 4}, {"k", 0}, {"value", 0.2 + 0.01 * (i % 50)}});
      io.read(256 * 2 * sizeof(float));
      QTest::qWait(10);
    }
    QTRY_VERIFY_WITH_TIMEOUT(client.latencyMetrics().value("samples").toInt() >= 2, 3000);
    const auto lat = client.latencyMetrics();
    std::cout << "[PHANTOM-LINK-LOOPBACK] samples=" << lat.value("samples").toInt()
              << " median=" << lat.value("medianMs").toDouble() << " ms"
              << " p95=" << lat.value("p95Ms").toDouble() << " ms"
              << " p99=" << lat.value("p99Ms").toDouble() << " ms"
              << " jitter=" << lat.value("jitterMs").toDouble() << " ms"
              << " loss=" << lat.value("lossPercent").toDouble() << "%"
              << " quality=" << lat.value("quality").toString().toStdString()
              << " hostEditConflicts=" << io.editConflicts.load() << "\n";
    QCOMPARE(io.editConflicts.load(), quint64(0));
    QVERIFY(lat.value("medianMs").toDouble() < 50.0);
    io.stopStream();
  }

  void testApplicationBackgroundReleasesGesturesAndAutoReconnects() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    std::vector<float> signal(48000 * 30);
    for (std::size_t i = 0; i < signal.size(); ++i) {
      signal[i] = 0.25f * std::sin(2.0f * 3.14159265f * 220.0f * static_cast<float>(i) / 48000.0f);
    }
    host.audioEngine().loadDeckBuffer(0, signal, signal, 124.0f);
    host.audioEngine().loadDeckBuffer(1, signal, signal, 124.0f);
    host.perform({{"id", 0}, {"op", "play"}, {"value", 1}});
    host.perform({{"id", 1}, {"op", "play"}, {"value", 1}});
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());

    auto& io = host.audioIo();
    io.startStream(256, 2);
    struct IoGuard {
      djfila::EngineAudioIoDevice& dev;
      ~IoGuard() { dev.stopStream(); }
    } ioGuard{io};

    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("BackgroundHost"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port = host.linkState().value("tcpPort").toInt();
    const QString pin = host.linkPairingInfo().value("pin").toString();
    const QString fp = host.linkState().value("fingerprint").toString();

    djfila::PhantomLinkService client(tmp.filePath("bg-client.sqlite"), QStringLiteral("AndroidLockPhone"));
    client.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);

    // Hold a remote platter scratch on Deck A, then simulate Android locking/backgrounding.
    client.sendJogEvent(0, true, 0.0, 0.0);
    QTRY_VERIFY_WITH_TIMEOUT(host.audioEngine().deck(0).scratching, 2000);

    const qint64 frameABefore = host.state(0).value("frame").toLongLong();
    const qint64 frameBBefore = host.state(1).value("frame").toLongLong();

    client.notifyApplicationState(false);
    // Reliable TCP release must clear host scratch quickly without waiting for the 1500 ms watchdog.
    QTRY_VERIFY_WITH_TIMEOUT(!host.audioEngine().deck(0).scratching, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(client.status().value("clientBackgrounded").toBool(), 1500);

    for (int i = 0; i < 8; ++i) {
      const QByteArray blk = io.read(256 * 2 * sizeof(float));
      QCOMPARE(blk.size(), static_cast<qsizetype>(256 * 2 * sizeof(float)));
    }
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());
    QVERIFY(host.state(0).value("frame").toLongLong() > frameABefore);
    QVERIFY(host.state(1).value("frame").toLongLong() > frameBBefore);

    // Simulate a Wi-Fi / host session drop while phone is locked, then host returns on the same port.
    host.linkStopSession();
    QTRY_VERIFY_WITH_TIMEOUT(client.status().value("state").toInt() !=
                             static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    // Host audio MUST still be playing uninterrupted through the Link drop!
    for (int i = 0; i < 6; ++i) io.read(256 * 2 * sizeof(float));
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());

    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("BackgroundHost"), port, false);
    QTRY_COMPARE_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt(), port, 3000);

    // Returning Android to foreground must automatically reconnect with zero PIN.
    client.notifyApplicationState(true);
    QTRY_COMPARE_WITH_TIMEOUT(client.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 5000);
    QCOMPARE(host.linkConnectedControllers().size(), 1);
    QVERIFY(!client.status().value("clientBackgrounded").toBool());
    QVERIFY(host.state(0).value("playing").toBool());
    QVERIFY(host.state(1).value("playing").toBool());
    QCOMPARE(io.editConflicts.load(), quint64(0));
  }

  void testDuplicatePendingAndReconnectingSessionsCleanup() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    auto hostStorage = std::make_unique<djfila::StudioBackend>();
    auto& host = *hostStorage;
    QVERIFY(host.loadDemoTracks());
    host.linkStartHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                       QStringLiteral("DupAuditHost"), 0, true);
    QTRY_VERIFY_WITH_TIMEOUT(host.linkState().value("tcpPort").toInt() > 0, 3000);
    const int port = host.linkState().value("tcpPort").toInt();
    const QString pin = host.linkPairingInfo().value("pin").toString();
    const QString fp = host.linkState().value("fingerprint").toString();

    const QString sharedDb = tmp.filePath("same-phone.sqlite");
    djfila::PhantomLinkService pending1(sharedDb, QStringLiteral("SamePhone"));
    pending1.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(host.linkPendingApprovals().size(), 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(pending1.status().value("pendingApproval").toBool(), 3000);
    QCOMPARE(host.linkConnectedControllers().size(), 0);

    // Second pending session from the exact same identity must cleanly evict the first.
    djfila::PhantomLinkService pending2(sharedDb, QStringLiteral("SamePhone"));
    pending2.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), pin, fp, 1);
    QTRY_VERIFY_WITH_TIMEOUT(pending2.status().value("pendingApproval").toBool(), 3000);
    QTest::qWait(150);
    QCOMPARE(host.linkPendingApprovals().size(), 1);
    QCOMPARE(host.linkConnectedControllers().size(), 0);

    const QString devId = host.linkPendingApprovals().first().toMap().value("deviceId").toString();
    host.linkApprovePending(devId, 0x0F, true, true, false);
    QTRY_COMPARE_WITH_TIMEOUT(host.linkConnectedControllers().size(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(pending2.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    QCOMPARE(host.linkPendingApprovals().size(), 0);

    // Hold a scratch on Deck A, then open a rapid duplicate trusted session with the same identity.
    pending2.sendJogEvent(0, true, 0.0, 0.0);
    QTRY_VERIFY_WITH_TIMEOUT(host.audioEngine().deck(0).scratching, 2000);

    djfila::PhantomLinkService liveReconnect(sharedDb, QStringLiteral("SamePhone"));
    liveReconnect.connectManual(QStringLiteral("127.0.0.1"), static_cast<quint16>(port), QString(), fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(liveReconnect.status().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    // Late teardown of pending2's old socket must NOT erase liveReconnect from host peers
    // and must release pending2's held scratch safely.
    QTRY_VERIFY_WITH_TIMEOUT(!host.audioEngine().deck(0).scratching, 2000);
    QTest::qWait(250);
    QCOMPARE(host.linkConnectedControllers().size(), 1);
    QCOMPARE(host.linkPendingApprovals().size(), 0);

    liveReconnect.sendCommand({{"id", 0}, {"op", "tempo"}, {"value", 1.07}});
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(host.state(0).value("speed").toDouble() - 1.07) < 1e-3, 3000);
  }

  void testErrorClarityManualReconnectAndDiscoveryGoodbye() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    djfila::PhantomLinkService host(tmp.filePath("clarity-host.sqlite"), QStringLiteral("ClarityHost"));
    auto clientStorage = std::make_unique<djfila::StudioBackend>();
    auto& client = *clientStorage;

    // 1. Invalid manual IP/port and invalid QR URI must report clear errors without locking client mode.
    client.linkConnectManual(QString(), 0, QStringLiteral("123456"));
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("lastErrorCode").toString(),
                              QStringLiteral("INVALID_INPUT"), 3000);
    QVERIFY(!client.linkState().value("lastError").toString().isEmpty());
    QCOMPARE(client.linkState().value("role").toString(), QStringLiteral("standalone"));

    client.linkConnectQr(QStringLiteral("http://not-a-phantomlink-uri"));
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("lastErrorCode").toString(),
                              QStringLiteral("INVALID_QR"), 3000);
    QVERIFY(!client.linkState().value("lastError").toString().isEmpty());
    QCOMPARE(client.linkState().value("role").toString(), QStringLiteral("standalone"));

    // 2. Start Windows host and verify bad PIN yields clear BAD_PIN error in Disconnected state.
    host.startHost(static_cast<int>(djfila::LinkOperatingMode::RemoteController),
                   QStringLiteral("ClarityHost"), 0, false);
    QTRY_VERIFY_WITH_TIMEOUT(host.status().value("tcpPort").toInt() > 0, 3000);
    const int port = host.status().value("tcpPort").toInt();
    const QString pin = host.pairingInfo().value("pin").toString();
    const QString fp = host.status().value("fingerprint").toString();
    const QString wrongPin = (pin == QStringLiteral("000000")) ? QStringLiteral("111111") : QStringLiteral("000000");

    client.linkConnectManual(QStringLiteral("127.0.0.1"), port, wrongPin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("lastErrorCode").toString(),
                              QStringLiteral("BAD_PIN"), 3000);
    QCOMPARE(client.linkState().value("state").toInt(),
             static_cast<int>(djfila::LinkConnectionState::Disconnected));
    QVERIFY(client.linkState().value("lastError").toString().contains(QStringLiteral("PIN")));
    QVERIFY(!client.linkState().value("canReconnect").toBool());
    // Client safety invariant: remains in client role until explicit Return to Standalone.
    QCOMPARE(client.linkState().value("role").toString(), QStringLiteral("client"));

    // 3. Return to standalone, pair cleanly, then test host disconnect -> one-tap linkReconnect().
    client.linkStopSession();
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("role").toString(), QStringLiteral("standalone"), 3000);
    client.linkConnectManual(QStringLiteral("127.0.0.1"), port, pin, fp, 1);
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    QVERIFY(client.linkState().value("lastError").toString().isEmpty());
    QVERIFY(!client.linkTrustedDevices().isEmpty());

    const QString clientId = host.connectedControllers().first().toMap().value("deviceId").toString();
    host.disconnectController(clientId);
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("lastErrorCode").toString(),
                              QStringLiteral("DISCONNECTED_BY_HOST"), 3000);
    QCOMPARE(client.linkState().value("state").toInt(),
             static_cast<int>(djfila::LinkConnectionState::Disconnected));
    QVERIFY(client.linkState().value("canReconnect").toBool());
    QCOMPARE(client.linkState().value("role").toString(), QStringLiteral("client"));

    client.linkReconnect();
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("state").toInt(),
                              static_cast<int>(djfila::LinkConnectionState::Connected), 3000);
    QCOMPARE(host.connectedControllers().size(), 1);

    // 4. Discovery finds host with previouslyPaired=true and removes it immediately on host goodbye.
    client.linkStopSession();
    QTRY_COMPARE_WITH_TIMEOUT(client.linkState().value("role").toString(), QStringLiteral("standalone"), 3000);
    client.linkStartDiscovery();
    QTRY_VERIFY_WITH_TIMEOUT(!client.linkDiscoveredHosts().isEmpty(), 4000);
    bool foundPairedHost = false;
    for (const auto& entry : client.linkDiscoveredHosts()) {
      const auto m = entry.toMap();
      if (m.value("fingerprint").toString().compare(fp, Qt::CaseInsensitive) == 0) {
        foundPairedHost = m.value("previouslyPaired").toBool();
      }
    }
    QVERIFY2(foundPairedHost, "Expected discovered host to be flagged previouslyPaired after pairing");

    host.stopSession();
    QTRY_VERIFY_WITH_TIMEOUT(client.linkDiscoveredHosts().isEmpty(), 3000);
    client.linkStopDiscovery();
  }
};

int main(int argc, char** argv) {
  QGuiApplication app(argc,argv);
  const auto args=app.arguments();
  if (args.size()==6 && args[1]=="--phantom-link-peer") {
    djfila::PhantomLinkService peer(args[2],QStringLiteral("Sleepy"));
    QTimer hold;
    bool sentTempo=false;
    QObject::connect(&hold,&QTimer::timeout,&app,[&] {
      if (peer.status().value("state").toInt()!=4) return;
      if (!sentTempo) {
        peer.sendContinuousControl({{"id",0},{"op","tempo"},{"value",1.05}});
        sentTempo=true;
      }
      peer.sendJogEvent(0,true,0.,0.);
    });
    hold.start(30);
    peer.connectManual("127.0.0.1",quint16(args[3].toInt()),args[4],args[5],1);
    QTimer::singleShot(30000,&app,&QCoreApplication::quit);
    return app.exec();
  }
  PhantomLinkTests tests;
  return QTest::qExec(&tests,argc,argv);
}
#include "phantom_link_tests.moc"
