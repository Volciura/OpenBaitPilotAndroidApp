#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>
#include <QNetworkDatagram>
#include "autopilot_bridge.h"
#include "autopilot_wire.h"

namespace {
QByteArray mav(uint32_t id, QByteArray payload) {
    uint8_t out[OBP_MAV_FRAME_MAX], sequence = 0;
    const auto size = obp_mav_pack(id, reinterpret_cast<const uint8_t*>(payload.constData()),
                                 uint8_t(payload.size()), 1, 1, &sequence, out);
    return QByteArray(reinterpret_cast<char*>(out), int(size));
}
QByteArray gps(bool valid, bool motion = true) {
    QByteArray payload(30, 0);
    payload[28] = valid ? 2 : 1;
    obp_w16(reinterpret_cast<uint8_t*>(payload.data()) + 24, motion ? 125 : UINT16_MAX);
    return mav(24, payload);
}
QByteArray position(uint32_t stamp) {
    QByteArray payload(28, 0);
    auto *data = reinterpret_cast<uint8_t*>(payload.data());
    obp_w32(data, stamp); obp_w32(data + 4, 500000000); obp_w32(data + 8, 300000000);
    obp_w16(data + 20, 125);
    return mav(33, payload);
}
QByteArray heading(uint32_t stamp) {
    QByteArray payload(28, 0); // North-facing, level boat: valid zero angles.
    obp_w32(reinterpret_cast<uint8_t*>(payload.data()), stamp);
    return mav(30, payload);
}
QByteArray heartbeat() { QByteArray payload(9, 0); payload[8] = 3; return mav(0, payload); }
bool feed(AutopilotNavigationState &state, const QByteArray &frame, uint32_t now) {
    return state.feed(reinterpret_cast<const uint8_t*>(frame.constData()), now);
}
bool stateIs(const QSignalSpy &spy, bool position, bool speed, bool heading, bool transport) {
    if (spy.isEmpty()) return false;
    const auto value = spy.last();
    return value[0].toBool() == position && value[1].toBool() == speed &&
        value[2].toBool() == heading && value[3].toBool() == transport;
}
}

class NavigationFreshnessTest : public QObject {
    Q_OBJECT
private slots:
    void fixLossDuplicatesAndClockWrap() {
        AutopilotNavigationState state;
        QVERIFY(!feed(state, position(10), 10)); // A heartbeat/position alone is not a GPS fix.
        QVERIFY(feed(state, gps(true), 20));
        QVERIFY(feed(state, position(0xfffffff0U), 20));
        QVERIFY(feed(state, heading(0xfffffff0U), 20));
        QVERIFY(state.position && state.speed && state.heading);
        QVERIFY(feed(state, position(25), 30)); // MCU tick rollover is forward progress.
        QVERIFY(feed(state, heading(25), 30));
        QVERIFY(!feed(state, position(24), 40));
        QVERIFY(!feed(state, heading(25), 40));
        QVERIFY(feed(state, gps(false), 50));
        QVERIFY(!state.position && !state.speed && state.heading && state.transport);
        QVERIFY(!feed(state, position(26), 60)); // A delayed position cannot undo explicit fix loss.
        QVERIFY(feed(state, gps(true, false), 70));
        QVERIFY(feed(state, position(27), 70));
        QVERIFY(state.position && !state.speed);
        state.reset();
        QVERIFY(feed(state, gps(true), 100));
        QVERIFY(feed(state, position(1), 100)); // Reconnect permits a restarted MCU clock.
        QVERIFY(feed(state, heading(1), 100));
        for (uint32_t now = 500; now <= 3500; now += 500) {
            feed(state, heartbeat(), now);
            feed(state, gps(true), now);
            QVERIFY(!feed(state, position(1), now)); // Replayed data must not extend freshness.
            QVERIFY(!feed(state, heading(1), now));
        }
        QVERIFY(!state.position && !state.speed && !state.heading && state.transport);
        state.tick(6500);
        QVERIFY(!state.transport);
        state.reset();
        feed(state, gps(true), 0xfffffff0U); feed(state, position(2), 0xfffffff0U);
        state.tick(20); QVERIFY(state.position); // Host monotonic timer rollover.
        state.tick(4000); QVERIFY(!state.position);
    }
    void legalTrailingZeroTruncation() {
        AutopilotNavigationState state;
        QByteArray raw(29, 0); raw[28] = 2;
        QVERIFY(feed(state, mav(24, raw), 100));
        QByteArray pos(8, 0); // Longitude/speed/heading are all zero and legally trimmed.
        obp_w32(reinterpret_cast<uint8_t*>(pos.data()), 1);
        obp_w32(reinterpret_cast<uint8_t*>(pos.data()) + 4, 500000000);
        QVERIFY(feed(state, mav(33, pos), 100));
        QVERIFY(feed(state, mav(30, QByteArray(1, char(1))), 100)); // All-zero angles.
        QVERIFY(state.position && state.heading);
        state.reset();
        QVERIFY(feed(state, mav(24, raw), 100));
        QVERIFY(feed(state, mav(33, QByteArray(1, char(1))), 100)); // Legitimate (0,0), fix known.
        QVERIFY(state.position);
    }
    void independentSourcesAndHistory() {
        LiveNavigationSources sources;
        sources.update(true, true, true);
        sources.positionReceived(true); sources.headingReceived(true);
        QVERIFY(!sources.positionStale() && !sources.headingStale());
        sources.update(false, false, true);
        QVERIFY(sources.positionStale() && sources.speedStale() && !sources.headingStale());
        sources.positionReceived(false); // Sonar/external GPS or a replayed log takes ownership.
        QVERIFY(!sources.positionStale() && !sources.speedStale());
        sources.update(false, false, false); // Later OBP disconnect does not erase that source.
        QVERIFY(!sources.positionStale() && sources.headingStale());
        sources.headingReceived(false);
        QVERIFY(!sources.arrowStale());
        sources.update(true, true, true); sources.positionReceived(true);
        QVERIFY(!sources.positionStale());
        sources.update(false, false, false);
        QVERIFY(sources.positionStale());
    }
    void newChannelDoesNotReuseHistoricalHeading() {
        LiveNavigationSources sources;
        sources.positionReceived(false); sources.headingReceived(false); // A recorded track.
        sources.update(true, true, false);
        sources.positionReceived(true);
        QVERIFY(!sources.positionStale() && sources.headingStale() && sources.arrowStale());
        sources.headingReceived(false); // An independent live compass may supply the next heading.
        QVERIFY(!sources.arrowStale());
        sources.update(false, false, false);
        QVERIFY(sources.arrowStale());
        sources.update(true, true, false); sources.positionReceived(true);
        QVERIFY(sources.arrowStale()); // Reconnect cannot reuse the old compass/track heading.
        sources.update(true, true, true); sources.headingReceived(true);
        QVERIFY(!sources.arrowStale());
        sources.positionReceived(false); sources.headingReceived(false);
        sources.update(false, false, false);
        QVERIFY(!sources.arrowStale()); // AP disconnect leaves a wholly independent source alone.
    }
    void bridgeLifecycleWithLiveHeartbeat() {
        QTemporaryDir settings;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("OBP-Navigation-Test");
        QCoreApplication::setApplicationName("Freshness");
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost), 0));
        QHostAddress client; quint16 port = 0;
        ObpMavParser parser{}; ObpTunnelRx tunnel{};
        uint8_t mavSequence = 0; uint32_t transfer = 0;
        connect(&server, &QUdpSocket::readyRead, this, [&] {
            while (server.hasPendingDatagrams()) {
                const auto packet = server.receiveDatagram();
                client = packet.senderAddress(); port = packet.senderPort();
                for (unsigned char byte : packet.data()) {
                    if (!obp_mav_feed(&parser, byte, 100)) continue;
                    const auto n = obp_tunnel_accept(&tunnel, parser.bytes, 1, 1, 100);
                    if (!n) continue;
                    using namespace AutopilotWire;
                    const auto request = decode(QByteArray(reinterpret_cast<char*>(tunnel.bytes), int(n) - 1));
                    const uint8_t type = uint8_t(request[1]);
                    QByteArray data;
                    put16(data, type == 1 ? 0 : 4); // Schema 2: read-only points, no selected lake.
                    if (type == 1) { put32(data, 2); put16(data, 64); put16(data, 0); }
                    const auto response = frame(type | 0x80, get32(request, 4), get32(request, 8), data, 100);
                    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                    const auto size = obp_tunnel_pack(reinterpret_cast<const uint8_t*>(response.constData()), response.size(),
                        ++transfer, 1, 1, 255, 190, &mavSequence, batch);
                    server.writeDatagram(reinterpret_cast<char*>(batch), int(size), client, port);
                }
            }
        });
        AutopilotBridge bridge;
        auto profile = bridge.profile(); profile["host"] = "127.0.0.1"; profile["port"] = server.localPort();
        QVERIFY(bridge.saveProfile(profile));
        QSignalSpy state(&bridge, &AutopilotBridge::navigationStateChanged);
        QSignalSpy frames(&bridge, &AutopilotBridge::navigationFrame);
        bridge.start();
        QTRY_VERIFY(bridge.status().contains("не выбрал озеро"));
        auto send = [&](const QByteArray &bytes) { server.writeDatagram(bytes, client, port); };
        send(gps(true) + position(100) + heading(100));
        QTRY_VERIFY(stateIs(state, true, true, true, true));
        send(gps(false) + heartbeat());
        QTRY_VERIFY(stateIs(state, false, false, true, true));
        const int before = frames.size();
        send(position(101)); QTest::qWait(50);
        QCOMPARE(frames.size(), before); // Position after fix loss is not sent to Dataset.
        send(gps(true) + position(102) + heading(102));
        QTRY_VERIFY(stateIs(state, true, true, true, true));
        QTimer heartbeatTimer;
        connect(&heartbeatTimer, &QTimer::timeout, this, [&] { send(heartbeat()); });
        heartbeatTimer.start(100);
        QTRY_VERIFY_WITH_TIMEOUT(stateIs(state, false, false, false, true), 4500);
        heartbeatTimer.stop();
        bridge.stop(); QVERIFY(stateIs(state, false, false, false, false));
        bridge.start();
        QTRY_VERIFY(bridge.status().contains("не выбрал озеро"));
        QVERIFY(stateIs(state, false, false, false, false));
        QUdpSocket stranger;
        stranger.writeDatagram(gps(true) + position(1) + heading(1), client, port);
        QTest::qWait(50); QVERIFY(stateIs(state, false, false, false, false));
        auto corrupt = gps(true); corrupt[corrupt.size() - 1] ^= 1;
        send(corrupt + position(1));
        QTest::qWait(50); QVERIFY(!state.last()[0].toBool());
        send(gps(true) + position(1) + heading(1));
        QTRY_VERIFY(stateIs(state, true, true, true, true));
        bridge.stop(); QVERIFY(stateIs(state, false, false, false, false));
    }
};
QTEST_GUILESS_MAIN(NavigationFreshnessTest)
#include "navigation_freshness_test.moc"
