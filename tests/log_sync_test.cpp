#include <QtTest>
#include <QNetworkDatagram>
#include <QTemporaryDir>
#include <QSettings>
#include "autopilot_bridge.h"
#include "autopilot_wire.h"
extern "C" {
#include "bridge_protocol.h"
void fixture_init(BridgeProtocol *);
void fixture_capture(BridgeProtocol *,Autopilot *,unsigned);
void fixture_process(BridgeProtocol *);
}

class LogSyncTest : public QObject {
    Q_OBJECT
private slots:
    void downloadResumeAndExport() {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,folder.path());
        QCoreApplication::setOrganizationName("OBP-Log-Test");
        QCoreApplication::setApplicationName("LogSync");
        Autopilot boat;
        Autopilot_Init(&boat,nullptr,0);
        boat.waypoints.selected=1;
        boat.waypoints.lakes[0].points[0]={{500000000,300000000},1,0};
        BridgeProtocol wire={};
        fixture_init(&wire);
        QCOMPARE(wire.log.status,int(LOG_RECORDING));
        fixture_capture(&wire,&boat,9);
        QCOMPARE(wire.log.written,9u);
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress::LocalHost,0));
        ObpMavParser parser{}; ObpTunnelRx tunnel{};
        uint8_t seq=0;
        quint32 transfer=0;
        QElapsedTimer clock;
        clock.start();
        bool loseFirst=true, pause=false, legacy=true;
        quint32 highest=0;
        QList<quint32> requests;
        connect(&server,&QUdpSocket::readyRead,this,[&] {
            while(server.hasPendingDatagrams()) {
                const auto packet=server.receiveDatagram();
                const uint32_t now=clock.elapsed();
                for(unsigned char c:packet.data()) {
                    if(!obp_mav_feed(&parser,c,now)) continue;
                    const auto len=obp_tunnel_accept(&tunnel,parser.bytes,1,1,now);
                    if(!len) continue;
                    auto raw=AutopilotWire::decode(QByteArray(reinterpret_cast<char*>(tunnel.bytes),int(len)-1));
                    QVERIFY(raw.size()>=20);
                    int type=quint8(raw[1]);
                    if(type==14) {
                        quint32 at=AutopilotWire::get32(raw,28);
                        requests.append(at); highest=qMax(highest,at);
                    }
                    GPS_Data gps{}; OrientationData imu{};
                    uint8_t out[BRIDGE_FRAME_MAX];
                    size_t n=0;
                    for(size_t i=0;i<len;++i)
                        n=BridgeProtocol_Feed(&wire,tunnel.bytes[i],&boat,&gps,&imu,now,out);
                    QVERIFY(n>0);
                    if(legacy && type==13) {
                        QByteArray status; AutopilotWire::put16(status,AP_BAD_COMMAND);
                        auto reply=AutopilotWire::frame(141,wire.session,wire.last_seq,status,now);
                        n=reply.size(); memcpy(out,reply.constData(),n);
                    }
                    fixture_process(&wire);
                    if(type==14 && n>160 && loseFirst) { loseFirst=false; continue; }
                    if(type==14 && highest>=240 && !pause) { pause=true; continue; }
                    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                    size_t size=obp_tunnel_pack(out,n,++transfer,1,1,255,190,&seq,batch);
                    server.writeDatagram(reinterpret_cast<char*>(batch),int(size),packet.senderAddress(),packet.senderPort());
                }
            }
        });
        auto root=folder.filePath("logs");
        AutopilotBridge bridge(nullptr,root);
        auto *logs=qobject_cast<BoatLogTransfer*>(bridge.boatLogs());
        QVERIFY(logs);
        auto profile=bridge.profile(); profile["host"]="127.0.0.1"; profile["port"]=server.localPort();
        QVERIFY(bridge.saveProfile(profile)); bridge.start();
        QTRY_VERIFY(!logs->busy() && bridge.waypoints().size()==1);
        QVERIFY(bridge.downloadLogs());
        QTRY_VERIFY(!logs->busy());
        QVERIFY(!logs->available() && logs->status().contains("недоступна"));
        legacy=false;
        QVERIFY(bridge.downloadLogs());
        QTRY_VERIFY_WITH_TIMEOUT(pause,5000);
        QVERIFY(!loseFirst && logs->available());
        bridge.stop();
        QTRY_VERIFY(!logs->busy());
        QVERIFY(logs->status().contains("прервалась"));
        fixture_capture(&wire,&boat,3);
        requests.clear();
        bridge.start();
        QTRY_COMPARE(bridge.waypoints().size(),1);
        QVERIFY(bridge.downloadLogs());
        QTRY_VERIFY_WITH_TIMEOUT(!logs->busy(),6000);
        QVERIFY(!requests.isEmpty());
        QCOMPARE(requests.first(),240u);
        QVERIFY2(logs->status().contains("завершена"),qPrintable(logs->status()));
        QVERIFY(bridge.downloadLogs());
        QTRY_VERIFY(!logs->busy());
        QVERIFY(logs->status().contains("— 0."));
        bridge.stop();
        // App restarts with no network. Only the already verified prefix
        // of each archive may be exported.
        BoatLogTransfer offline(root);
        QTRY_VERIFY(!offline.busy() && offline.available());
        QFile csv(folder.filePath("autopilot.csv"));
        offline.exportCsv(QUrl::fromLocalFile(csv.fileName()));
        QTRY_VERIFY(!offline.busy());
        QVERIFY(csv.open(QIODevice::ReadOnly));
        auto rows=csv.readAll().trimmed().split('\n');
        QCOMPARE(rows.size(),13);
        QCOMPARE(rows.first().split(',').size(),41);
        for(int i=1;i<=12;++i) {
            auto fields=rows[i].split(',');
            QCOMPARE(fields.size(),41);
            QCOMPARE(fields[1].toInt(),i<=9?1:2);
            QCOMPARE(fields[4].toInt(),i);
            QCOMPARE(fields[8],QByteArray("50.1234567"));
            QCOMPARE(fields[9],QByteArray("-37.9876543"));
            QCOMPARE(fields[15].toInt(),1500+i);
            QCOMPARE(fields[32],QByteArray("11.75"));
        }
    }
};
QTEST_GUILESS_MAIN(LogSyncTest)
#include "log_sync_test.moc"
