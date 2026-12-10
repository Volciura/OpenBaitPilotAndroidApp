#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>
#include <QNetworkDatagram>
#include "autopilot_bridge.h"

class BridgeTest : public QObject {
    Q_OBJECT
private slots:
    void profileAndTransport() {
        QTemporaryDir storage;
        QVERIFY(storage.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, storage.path());
        QCoreApplication::setOrganizationName("OBP-Test");
        QCoreApplication::setApplicationName("BridgeTest");
        AutopilotBridge bridge;
        auto profile = bridge.profile();
        QCOMPARE(profile.value("port").toInt(), 14445);
        profile["host"] = "not-an-address";
        QVERIFY(!bridge.saveProfile(profile));
        profile = bridge.profile();
        profile["port"] = 14444;
        QVERIFY(!bridge.saveProfile(profile));
        profile = bridge.profile();
        profile["cruisePercent"] = 101;
        QVERIFY(!bridge.saveProfile(profile));
        QUdpSocket peer;
        QVERIFY(peer.bind(QHostAddress(QHostAddress::LocalHost), 0));
        profile = bridge.profile();
        profile["host"] = "127.0.0.1";
        profile["port"] = peer.localPort();
        QVERIFY(bridge.saveProfile(profile));
        AutopilotBridge restored;
        QCOMPARE(restored.profile(), profile);
        bridge.start();
        QVERIFY(bridge.running());
        QTRY_VERIFY(peer.hasPendingDatagrams());
        auto registration = peer.receiveDatagram();
        QCOMPARE(registration.data().size(), 0);
        // Traffic from an unrelated endpoint must not be counted.
        QUdpSocket stranger;
        stranger.writeDatagram("noise", registration.senderAddress(), registration.senderPort());
        QTest::qWait(50);
        QCOMPARE(bridge.receivedBytes(), qulonglong(0));
        peer.writeDatagram("abc", registration.senderAddress(), registration.senderPort());
        peer.writeDatagram("defgh", registration.senderAddress(), registration.senderPort());
        QTRY_COMPARE(bridge.receivedBytes(), qulonglong(8));
        bridge.stop();
        while(peer.hasPendingDatagrams()) peer.receiveDatagram();
        QVERIFY(!bridge.running());
        bridge.start();
        QTRY_VERIFY(peer.hasPendingDatagrams());
        QCOMPARE(peer.receiveDatagram().data().size(), 0);
        QCOMPARE(bridge.receivedBytes(), qulonglong(0));
        bridge.stop();
    }
};
QTEST_GUILESS_MAIN(BridgeTest)
#include "autopilot_bridge_test.moc"
