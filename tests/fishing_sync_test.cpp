#include <QtTest>
#include <QNetworkDatagram>
#include <QSettings>
#include <QTemporaryDir>
#include "autopilot_bridge.h"
#include "autopilot_wire.h"
#include "fishing_journal.h"
#include "fishing_sync.h"
extern "C" {
#include "bridge_protocol.h"
}
using namespace AutopilotWire;

namespace {
constexpr quint64 card=0x0123456789abcdefULL;
const QString key="0123456789abcdef";
QByteArray info(int number,quint64 media=card) {
    QByteArray b("\1\1",2); put16(b,64); put32(b,quint32(media)); put32(b,media>>32);
    put32(b,number); put32(b,0); put32(b,0); return b;
}
QByteArray header(int first,int last,int code,int count) {
    QByteArray b(4,0); b[0]=1; b[1]=code; b[2]=count;
    put32(b,quint32(card)); put32(b,card>>32);
    put32(b,first); put32(b,last); return b;
}
QByteArray record(int n,qint64 ms,int kind=2) {
    QByteArray r="FEV1"; r.append(char(kind)); r.append(char(ms?19:18)); r.append(char(0)); r.append(char(1));
    put32(r,n); put32(r,5678);
    auto t=QDateTime::fromMSecsSinceEpoch(ms,QTimeZone::UTC);
    put32(r,t.date().toString("yyyyMMdd").toUInt()); put32(r,t.time().msecsSinceStartOfDay());
    put32(r,-341234562); put32(r,1783456790);
    put32(r,-341234567); put32(r,1783456789);
    put32(r,-341234111); put32(r,1783456123);
    put32(r,334); put32(r,0x3fc00000); put32(r,0x020b);
    put32(r,crc32(r)); return r;
}
}

class FishingSyncTest : public QObject {
    Q_OBJECT
    QTemporaryDir tmp;
private slots:
    void initTestCase() {
        QVERIFY(tmp.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,tmp.path());
        QCoreApplication::setOrganizationName("OBP-Fishing-Test");
        QCoreApplication::setApplicationName("Fish");
    }
    void replayAndIntegrity() {
        auto path=tmp.filePath("resume.db");
        QByteArray req;
        const auto ms=QDateTime::currentMSecsSinceEpoch()-10000;
        {
            FishingJournal j(path); FishingSync s(j);
            QCOMPARE(s.next(0,req),17);
            s.receive(17,AP_BAD_COMMAND,{},0);
            QVERIFY(!s.next(10000,req));
            QCOMPARE(s.next(60000,req),17);
            s.receive(17,0,info(3),60000);
            QCOMPARE(s.next(60000,req),18);
            QCOMPARE(get32(req,8),1u);
            s.receive(18,0,header(1,3,FISH_ACTIVE,0),60000);
            QVERIFY(!s.next(61000,req));
            s.receive(17,0,info(3),63000);
            auto first=header(1,3,FISH_DATA,2)+record(1,ms,1);
            auto broken=record(2,ms);
            broken[21]=char(broken[21]^8);
            s.receive(18,0,first+broken,63000);
            QCOMPARE(j.cursor(key),0u);
            s.receive(17,0,info(3),68000);
            s.sample(true,14.4,ms-9000);
            s.sample(false,2.1,ms+450);
            s.sample(false,5.6,ms+1020);
            s.receive(18,0,first+record(2,ms),68000);
            QCOMPARE(j.cursor(key),2u);
            QCOMPARE(j.pending().size(),1);
            const auto v=j.pending().first().toMap();
            QCOMPARE(v["utcMs"].toLongLong(),ms);
            QCOMPARE(v["actualLat"].toDouble(),-34.1234562);
            QCOMPARE(v["lon"].toDouble(),178.3456789);
            QCOMPARE(v["hdop"].toDouble(),1.5);
            auto meta=v["telemetry"].toMap();
            QVERIFY(!meta.contains("waterC"));
            QCOMPARE(meta["depthM"].toDouble(),2.1);
            s.disconnectBoat();
        }
        FishingJournal j(path); FishingSync s(j);
        s.receive(17,0,info(3),1);
        QCOMPARE(s.next(1,req),18);
        QCOMPARE(get32(req,8),3u);
        s.receive(18,0,header(3,3,FISH_GAP,0),1);
        QCOMPARE(j.gaps(),1);
        QCOMPARE(j.cursor(key),3u);
        s.receive(17,0,info(3),6000);
        QVERIFY(!s.next(6000,req));
        s.receive(17,0,info(3,card+1),12000);
        QCOMPARE(s.next(12000,req),18);
        QCOMPARE(get32(req,8),1u);
        s.receive(18,0,header(1,3,FISH_DATA,1)+record(1,ms),12000);
        QCOMPARE(j.pending().size(),1);
        s.receive(17,0,info(4),18000);
        s.receive(18,0,header(4,4,FISH_DATA,1)+record(4,0),18000);
        QCOMPARE(j.pending().size(),2);
        QCOMPARE(j.pending().last().toMap()["utcMs"].toLongLong(),0LL);
        QVERIFY(j.pending().last().toMap()["telemetry"].toMap().isEmpty());
    }
    void reconnectAndBadDate() {
        FishingJournal j(tmp.filePath("clock.db"));
        FishingSync s(j);
        const auto ms=QDateTime::currentMSecsSinceEpoch()-10000;
        s.observe(0,{});
        s.receive(17,0,info(0),100);
        s.sample(true,16.3,ms+200);
        s.disconnectBoat();
        s.observe(0,{});
        auto invalid=record(1,ms);
        qToLittleEndian<quint32>(19931231,invalid.data()+16);
        qToLittleEndian<quint32>(crc32(invalid.first(60)),invalid.data()+60);
        s.receive(17,0,info(2),200);
        s.receive(18,0,header(1,2,FISH_DATA,2)+invalid+record(2,ms),200);
        QCOMPARE(j.cursor(key),2u);
        QCOMPARE(j.pending().size(),2);
        QCOMPARE(j.pending().at(0).toMap()["utcMs"].toLongLong(),0LL);
        QVERIFY(j.pending().at(0).toMap()["telemetry"].toMap().isEmpty());
        QCOMPARE(j.pending().at(1).toMap()["telemetry"].toMap()["waterC"].toDouble(),16.3);
        s.observe(1,{});
        s.sample(true,23,ms+100);
        s.receive(17,0,info(3),6000);
        s.receive(18,0,header(3,3,FISH_DATA,1)+record(3,ms),6000);
        QVERIFY(j.pending().last().toMap()["telemetry"].toMap().isEmpty());
    }
    void throughFirmware() {
        const auto ms=QDateTime::currentMSecsSinceEpoch()-10000;
        FishingJournal j(tmp.filePath("wire.db"));
        QVERIFY(j.startSession(0,"test",3,ms-60000));
        FishingSync sync(j);
        Autopilot firmware;
        Autopilot_Init(&firmware,nullptr,0);
        firmware.rc_ok=firmware.gps_ok=firmware.waypoints.selected=1;
        firmware.waypoints.lakes[0].points[0]={{-341234111,1783456123},1,0};
        firmware.waypoints.lakes[0].points[1]={{-341234567,1783456789},1,0};
        GPS_Data gps={}; OrientationData orientation={}; BridgeProtocol protocol={};
        auto &f=protocol.fish;
        f.media_id=card; f.status=LOG_RECORDING; f.last_no=2;
        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost),0));
        ObpMavParser parser{}; ObpTunnelRx tunnel{}; uint8_t seq=0; uint32_t transfer=0;
        QElapsedTimer clock; clock.start();
        int reads=0;
        connect(&server,&QUdpSocket::readyRead,this,[&] {
            while(server.hasPendingDatagrams()) {
                const auto packet=server.receiveDatagram();
                const uint32_t now=900000+uint32_t(clock.elapsed());
                for(unsigned char byte:packet.data()) {
                    if(!obp_mav_feed(&parser,byte,now)) continue;
                    const auto n=obp_tunnel_accept(&tunnel,parser.bytes,1,1,now);
                    if(!n) continue;
                    uint8_t out[BRIDGE_FRAME_MAX];
                    size_t size=0;
                    for(size_t i=0;i<n;++i)
                        size=BridgeProtocol_Feed(&protocol,tunnel.bytes[i],&firmware,&gps,&orientation,now,out);
                    QVERIFY(size>0);
                    if(f.phase==LOG_REQUESTED) {
                        ++reads;
                        QCOMPARE(f.first_no,1u);
                        const auto batch=record(1,ms,1)+record(2,ms);
                        memcpy(f.bytes,batch.constData(),batch.size());
                        f.count=2; f.result=FISH_DATA; f.phase=LOG_READY;
                    }
                    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                    const size_t bytes=obp_tunnel_pack(out,size,++transfer,1,1,255,190,&seq,batch);
                    server.writeDatagram(reinterpret_cast<char*>(batch),int(bytes),packet.senderAddress(),packet.senderPort());
                }
            }
        });
        AutopilotBridge bridge; bridge.attachFishing(sync);
        auto profile=bridge.profile(); profile["host"]="127.0.0.1"; profile["port"]=server.localPort();
        QVERIFY(bridge.saveProfile(profile)); bridge.start();
        QTRY_COMPARE_WITH_TIMEOUT(j.cursor(key),2u,5000);
        QCOMPARE(sync.currentLake(),0);
        QCOMPARE(reads,1);
        QCOMPARE(j.waypoints().size(),1);
        QCOMPARE(j.pending().size(),1);
        QVERIFY(j.entries().isEmpty());
        QVERIFY(j.deploy({{"pendingId",j.pending().first().toMap()["id"]},{"rod",1}}));
        QCOMPARE(j.stats()["bites"].toInt(),0);
        QCOMPARE(j.rods().first().toMap()["placeId"],j.waypoints().first().toMap()["placeId"]);
    }
};
QTEST_GUILESS_MAIN(FishingSyncTest)
#include "fishing_sync_test.moc"
