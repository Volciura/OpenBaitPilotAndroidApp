#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>
#include <QNetworkDatagram>
#include <cstring>
#include "autopilot_bridge.h"
#include "autopilot_wire.h"
extern "C" {
#include "bridge_protocol.h"
}
struct StoredSettings {
    QByteArray records[2];
    int writes=0;
    bool fail=false;
    static size_t read(void *ctx,unsigned slot,uint8_t *data,size_t capacity) {
        auto &s=*static_cast<StoredSettings*>(ctx);
        const auto &record=s.records[slot];
        if(size_t(record.size())>capacity) return 0;
        std::memcpy(data,record.constData(),record.size()); return size_t(record.size());
    }
    static int write(void *ctx,unsigned slot,const uint8_t *data,size_t size) {
        auto &s=*static_cast<StoredSettings*>(ctx);
        if(s.fail) return 0;
        ++s.writes; s.records[slot]=QByteArray(reinterpret_cast<const char*>(data),int(size)); return 1;
    }
};
class WaypointSyncTest : public QObject {
    Q_OBJECT
private slots:
    void homeAnchorSettings() {
        QTemporaryDir settings;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
        QCoreApplication::setOrganizationName("OBP-Anchor-Test");
        QCoreApplication::setApplicationName("Anchor");
        StoredSettings storage; AP_Storage io={&storage,StoredSettings::read,StoredSettings::write};
        Autopilot firmware; Autopilot_Init(&firmware,&io,0); firmware.rc_ok=1; firmware.mode=RC_GO;
        BridgeProtocol protocol={}; GPS_Data gps={}; OrientationData orientation={};
        QUdpSocket server; QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost),0));
        ObpMavParser parser{}; ObpTunnelRx tunnel{}; uint8_t seq=0; uint32_t transfer=0;
        QElapsedTimer clock; clock.start();
        bool allowSave=false, dropSetReply=true, silence=false;
        int setRequests=0;
        connect(&server,&QUdpSocket::readyRead,this,[&] {
            while(server.hasPendingDatagrams()) {
                const auto packet=server.receiveDatagram();
                if(silence) continue;
                const uint32_t now=700000+uint32_t(clock.elapsed()); // Not phone uptime.
                for(unsigned char byte:packet.data()) {
                    if(!obp_mav_feed(&parser,byte,now)) continue;
                    size_t received=obp_tunnel_accept(&tunnel,parser.bytes,1,1,now);
                    if(!received) continue;
                    const auto raw=AutopilotWire::decode(QByteArray(reinterpret_cast<char*>(tunnel.bytes),int(received)-1));
                    const bool setting=raw.size()>1 && quint8(raw[1])==3;
                    if(setting) ++setRequests;
                    if(allowSave) Autopilot_Flush(&firmware);
                    for(size_t i=0;i<received;++i) {
                        uint8_t out[384];
                        size_t n=BridgeProtocol_Feed(&protocol,tunnel.bytes[i],&firmware,&gps,&orientation,now,out);
                        if(!n) continue;
                        if(setting && dropSetReply) { dropSetReply=false; continue; }
                        uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                        size_t wireSize=obp_tunnel_pack(out,n,++transfer,1,1,255,190,&seq,batch);
                        server.writeDatagram(reinterpret_cast<char*>(batch),int(wireSize),packet.senderAddress(),packet.senderPort());
                    }
                }
            }
        });
        AutopilotBridge bridge;
        auto profile=bridge.profile(); profile["host"]="127.0.0.1"; profile["port"]=server.localPort();
        QVERIFY(bridge.saveProfile(profile)); bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorAvailable(),3000);
        QVERIFY(!bridge.homeAnchorEnabled() && !bridge.homeAnchorWritable());
        QVERIFY(!bridge.setHomeAnchorEnabled(true)); QCOMPARE(setRequests,0);
        firmware.mode=RC_SAVE; bridge.stop(); bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorWritable(),3000);
        QVERIFY(bridge.setHomeAnchorEnabled(true)); QVERIFY(bridge.homeAnchorBusy());
        QVERIFY(!bridge.homeAnchorEnabled()); // No optimistic checkbox success.
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorEnabled(),4000);
        QVERIFY(bridge.homeAnchorBusy()); QCOMPARE(firmware.settings.home_anchor_enabled,1.f);
        QCOMPARE(storage.writes,0); QVERIFY(firmware.pending_save);
        QVERIFY(setRequests>=2); // Lost ACK retransmits the identical transaction.
        allowSave=true;
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.homeAnchorBusy(),3000);
        QVERIFY(bridge.homeAnchorStatus().contains("Сохранено в кораблике"));
        QCOMPARE(storage.writes,1); QCOMPARE(firmware.storage_generation,uint32_t(1));
        const int writesBeforeReconnect=setRequests;
        bridge.stop(); Autopilot_Init(&firmware,&io,0); firmware.mode=RC_SAVE; firmware.rc_ok=1;
        protocol={}; bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorWritable(),3000);
        QVERIFY(bridge.homeAnchorEnabled()); QCOMPARE(setRequests,writesBeforeReconnect);
        // A stale UI permission never bypasses the latest MCU mode.
        firmware.mode=RC_GO;
        QVERIFY(bridge.setHomeAnchorEnabled(false));
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.homeAnchorBusy(),3000);
        QCOMPARE(firmware.settings.home_anchor_enabled,1.f); QCOMPARE(setRequests,writesBeforeReconnect);
        QVERIFY(bridge.homeAnchorStatus().contains("Save"));
        firmware.mode=RC_SAVE; bridge.stop(); bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorWritable(),3000);
        QVERIFY(bridge.setHomeAnchorEnabled(false));
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.homeAnchorBusy(),3000);
        QVERIFY(!bridge.homeAnchorEnabled()); QCOMPARE(storage.writes,2);
        bridge.stop(); Autopilot_Init(&firmware,&io,0); firmware.mode=RC_SAVE; firmware.rc_ok=1;
        QCOMPARE(firmware.settings.home_anchor_enabled,0.f); protocol={}; bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorWritable(),3000);
        storage.fail=true;
        QVERIFY(bridge.setHomeAnchorEnabled(true));
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.homeAnchorBusy(),3000);
        QVERIFY(bridge.homeAnchorEnabled()); QVERIFY(bridge.homeAnchorStatus().contains("память кораблика недоступна"));
        QCOMPARE(storage.writes,2);
        // A disconnected write is never queued for a future connection.
        silence=true; QVERIFY(bridge.setHomeAnchorEnabled(false)); bridge.stop();
        QVERIFY(!bridge.homeAnchorBusy() && !bridge.homeAnchorAvailable());
        silence=false; storage.fail=false; firmware.pending_save=0;
        const int before=setRequests; bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.homeAnchorAvailable(),3000);
        QCOMPARE(setRequests,before); bridge.stop();
    }
    void firmwareToMapModel() {
        QTemporaryDir settings;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
        QCoreApplication::setOrganizationName("OBP-Map-Test");
        QCoreApplication::setApplicationName("Waypoints");
        Autopilot firmware; Autopilot_Init(&firmware,nullptr,0);
        firmware.waypoints.selected=1; firmware.waypoints.active=2;
        firmware.waypoints.lakes[2].points[0]={{500000000,300000000},1,0};
        firmware.waypoints.lakes[2].points[3]={{500001234,300004321},1,1};
        firmware.waypoints.lakes[0].points[1]={{100000000,200000000},1,0};
        BridgeProtocol protocol={}; GPS_Data gps={}; OrientationData orientation={};
        QUdpSocket server; QVERIFY(server.bind(QHostAddress(QHostAddress::LocalHost),0));
        ObpMavParser parser{}; ObpTunnelRx tunnel{}; uint8_t seq=0; uint32_t transfer=0;
        bool silence=false, corruptOnce=true, switchLake=false;
        int replies=0; QByteArray oldReply;
        QHostAddress clientAddress; quint16 clientPort=0;
        connect(&server,&QUdpSocket::readyRead,this,[&] {
            while(server.hasPendingDatagrams()) {
                auto packet=server.receiveDatagram();
                clientAddress=packet.senderAddress(); clientPort=packet.senderPort();
                if(silence) continue;
                for(unsigned char byte : packet.data()) {
                    if(!obp_mav_feed(&parser,byte,100)) continue;
                    size_t received=obp_tunnel_accept(&tunnel,parser.bytes,1,1,100);
                    if(!received) continue;
                    for(size_t i=0;i<received;++i) {
                    uint8_t out[384];
                    size_t n=BridgeProtocol_Feed(&protocol,tunnel.bytes[i],&firmware,&gps,&orientation,100,out);
                    if(!n) continue;
                    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                    size_t wireSize=obp_tunnel_pack(out,n,++transfer,1,1,255,190,&seq,batch);
                    QByteArray reply(reinterpret_cast<char*>(batch),int(wireSize)); ++replies;
                    uint8_t gpsRaw[30]={0}, gpsFrame[OBP_MAV_FRAME_MAX];
                    gpsRaw[28]=2; // Position is live only with a valid GPS_RAW_INT fix.
                    size_t gpsSize=obp_mav_pack(24,gpsRaw,sizeof(gpsRaw),1,1,&seq,gpsFrame);
                    server.writeDatagram(reinterpret_cast<char*>(gpsFrame),gpsSize,clientAddress,clientPort);
                    uint8_t nav[28]={0}, navFrame[OBP_MAV_FRAME_MAX];
                    obp_w32(nav,uint32_t(replies));
                    obp_w32(nav+4,503403635); obp_w32(nav+8,285354903);
                    size_t navSize=obp_mav_pack(33,nav,sizeof(nav),1,1,&seq,navFrame);
                    server.writeDatagram(reinterpret_cast<char*>(navFrame),navSize,clientAddress,clientPort);
                    if(corruptOnce) { reply[reply.size()-3]^=1; corruptOnce=false; }
                    // Deliberately split MAVLink frame across UDP datagrams.
                    server.writeDatagram(reply.first(3),clientAddress,clientPort);
                    server.writeDatagram(reply.mid(3),clientAddress,clientPort);
                    oldReply=reply;
                    if(switchLake && replies%4==0) { firmware.waypoints.active=0; switchLake=false; }
                    }
                }
            }
        });
        AutopilotBridge bridge;
        QSignalSpy navigation(&bridge,&AutopilotBridge::navigationFrame);
        auto profile=bridge.profile(); profile["host"]="127.0.0.1"; profile["port"]=server.localPort();
        QVERIFY(bridge.saveProfile(profile)); bridge.start();
        QTRY_COMPARE_WITH_TIMEOUT(bridge.waypoints().size(),2,6000);
        QVERIFY(navigation.count()>0);
        QCOMPARE(bridge.waypoints()[0].toMap()["label"].toString(),QString("Home"));
        QCOMPARE(bridge.waypoints()[1].toMap()["number"].toInt(),3);
        QCOMPARE(bridge.waypoints()[1].toMap()["latitude"].toDouble(),50.0001234);
        // Foreign UDP data and repeated late response cannot replace the model.
        const auto snapshot=bridge.waypoints();
        QUdpSocket stranger; stranger.writeDatagram(oldReply,clientAddress,clientPort);
        server.writeDatagram(oldReply,clientAddress,clientPort); QTest::qWait(100);
        QCOMPARE(bridge.waypoints(),snapshot);
        // Change the active lake while ten points are being read: no mixed snapshot.
        bridge.stop(); QCOMPARE(bridge.waypoints().size(),0);
        switchLake=true; replies=0; bridge.start();
        QTRY_COMPARE_WITH_TIMEOUT(bridge.waypoints().size(),1,6000);
        QCOMPARE(bridge.waypoints()[0].toMap()["number"].toInt(),1);
        QCOMPARE(bridge.waypoints()[0].toMap()["latitude"].toDouble(),10.0);
        // Missing/deleted points remove markers on periodic refresh.
        firmware.waypoints.lakes[0].points[1].valid=0;
        QTRY_VERIFY_WITH_TIMEOUT(bridge.waypoints().isEmpty(),8000);
        firmware.waypoints.lakes[0].points[1].valid=1;
        QTRY_COMPARE_WITH_TIMEOUT(bridge.waypoints().size(),1,8000);
        silence=true;
        QTRY_VERIFY_WITH_TIMEOUT(bridge.waypoints().isEmpty(),10000);
        // No active lake: never expose the default zero-index lake.
        bridge.stop(); firmware.waypoints.selected=0; silence=false; bridge.start();
        QTRY_VERIFY_WITH_TIMEOUT(bridge.status().contains("не выбрал озеро"),4000);
        QVERIFY(bridge.waypoints().isEmpty()); bridge.stop();
    }
};
QTEST_GUILESS_MAIN(WaypointSyncTest)
#include "waypoint_sync_test.moc"
