#include <QtTest>
#include <QNetworkDatagram>
#include <QTemporaryDir>
#include <QSettings>
#include "autopilot_bridge.h"
#include "autopilot_wire.h"
#include "sd_backup_transfer.h"
extern "C" {
#include "bridge_protocol.h"
int backup_fixture_init(BridgeProtocol *,Autopilot *,const void *,unsigned);
void backup_fixture_process(BridgeProtocol *,uint32_t);
int backup_fixture_read(const char *,void *,unsigned);
}

class SdBackupSyncTest : public QObject {
    Q_OBJECT
private slots:
    void preserveOriginalsAcrossDisconnect() {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,folder.path());
        QCoreApplication::setOrganizationName("OBP-Backup-Test");
        QCoreApplication::setApplicationName("BackupSync");
        Autopilot boat;
        Autopilot_Init(&boat,nullptr,0);
        boat.waypoints.selected=1;
        boat.waypoints.lakes[0].points[0]={{500000000,300000000},1,0};
        QByteArray torn("BBX1");
        for(int i=0;i<915;i++) torn.append(char(i));
        BridgeProtocol wire={};
        QVERIFY(backup_fixture_init(&wire,&boat,torn.constData(),unsigned(torn.size())));

        QUdpSocket server;
        QVERIFY(server.bind(QHostAddress::LocalHost,0));
        ObpMavParser parser{};
        ObpTunnelRx tunnel{};
        uint8_t seq=0;
        quint32 transfer=0;
        QElapsedTimer clock;
        clock.start();
        bool legacy=true,loseFirst=true,interrupt=true,paused=false;
        quint32 tornIndex=~quint32(0);
        QList<quint32> offsets;
        connect(&server,&QUdpSocket::readyRead,this,[&] {
            using namespace AutopilotWire;
            while(server.hasPendingDatagrams()) {
                const auto packet=server.receiveDatagram();
                const uint32_t now=uint32_t(clock.elapsed());
                for(unsigned char c:packet.data()) {
                    if(!obp_mav_feed(&parser,c,now)) continue;
                    const auto len=obp_tunnel_accept(&tunnel,parser.bytes,1,1,now);
                    if(!len) continue;
                    auto raw=decode(QByteArray(reinterpret_cast<char*>(tunnel.bytes),int(len)-1));
                    QVERIFY(raw.size()>=20);
                    const int type=quint8(raw[1]);
                    if(type==BRIDGE_BACKUP_READ || type==BRIDGE_BACKUP_LIST)
                        QCOMPARE(raw.size(),40);
                    uint8_t out[BRIDGE_FRAME_MAX];
                    size_t n=0;
                    if(legacy && type==BRIDGE_BACKUP_LIST) {
                        QByteArray status;
                        put16(status,AP_BAD_COMMAND);
                        auto reply=frame(type|0x80,get32(raw,4),get32(raw,8),status,now);
                        n=reply.size();
                        memcpy(out,reply.constData(),n);
                    } else {
                        GPS_Data gps{};
                        OrientationData imu{};
                        for(size_t i=0;i<len;i++)
                            n=BridgeProtocol_Feed(&wire,tunnel.bytes[i],&boat,&gps,&imu,now,out);
                        QVERIFY(n>0);
                        backup_fixture_process(&wire,now);
                    }
                    if(!legacy && type==BRIDGE_BACKUP_LIST) {
                        auto b=decode(QByteArray(reinterpret_cast<char*>(out),int(n)-1));
                        QVERIFY(b.size()>=22);
                        if(get16(b,16)==AP_OK && b.size()>=54 && b[19]==BACKUP_DATA) {
                            auto path=b.mid(50,b.size()-54);
                            if(path=="OBP/0000000A.BBX") tornIndex=get32(b,34);
                        }
                    }
                    if(type==BRIDGE_BACKUP_READ && get32(raw,28)==tornIndex) {
                        quint32 at=get32(raw,32);
                        offsets.append(at);
                        // Ignore the first data response to force a UDP retransmit.
                        if(loseFirst && n>BRIDGE_BACKUP_CHUNK) { loseFirst=false; continue; }
                        // Disconnect once the app has committed one complete chunk.
                        if(interrupt && at==BRIDGE_BACKUP_CHUNK) { paused=true; continue; }
                    }
                    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
                    size_t size=obp_tunnel_pack(out,n,++transfer,1,1,255,190,&seq,batch);
                    QVERIFY(size>0);
                    QCOMPARE(server.writeDatagram(reinterpret_cast<char*>(batch),int(size),
                             packet.senderAddress(),packet.senderPort()),qint64(size));
                }
            }
        });

        const auto root=folder.filePath("logs");
        {
            AutopilotBridge bridge(nullptr,root);
            auto *backup=qobject_cast<SdBackupTransfer*>(bridge.sdBackup());
            QVERIFY(backup);
            auto profile=bridge.profile();
            profile["host"]="127.0.0.1";
            profile["port"]=server.localPort();
            QVERIFY(bridge.saveProfile(profile));
            bridge.start();
            QTRY_VERIFY(!backup->busy() && bridge.waypoints().size()==1);
            QVERIFY(bridge.downloadBackup());
            QTRY_VERIFY(!backup->busy());
            QVERIFY(!backup->available());
            QVERIFY2(backup->status().contains("прошивк",Qt::CaseInsensitive),qPrintable(backup->status()));

            legacy=false;
            QVERIFY(bridge.downloadBackup());
            QTRY_VERIFY_WITH_TIMEOUT(paused,8000);
            QVERIFY(!loseFirst);
            QVERIFY(offsets.count(0)>=2);
            bridge.stop();
            QTRY_VERIFY(!backup->busy());
            QVERIFY(!backup->available());
        }

        // New app instance. No receiver state is carried across except files on disk.
        interrupt=false;
        offsets.clear();
        {
            AutopilotBridge bridge(nullptr,root);
            auto *backup=qobject_cast<SdBackupTransfer*>(bridge.sdBackup());
            QVERIFY(backup);
            bridge.start();
            QTRY_VERIFY(!backup->busy() && bridge.waypoints().size()==1);
            QVERIFY(bridge.downloadBackup());
            QTRY_VERIFY_WITH_TIMEOUT(!backup->busy(),8000);
            QVERIFY2(backup->status().contains("завершена"),qPrintable(backup->status()));
            QVERIFY(backup->available());
            QVERIFY(!offsets.isEmpty());
            QCOMPARE(offsets.first(),quint32(BRIDGE_BACKUP_CHUNK));

            // A second snapshot of the same card only needs a prefix CRC check.
            offsets.clear();
            QVERIFY(bridge.downloadBackup());
            QTRY_VERIFY_WITH_TIMEOUT(!backup->busy(),8000);
            QVERIFY2(backup->status().contains("завершена"),qPrintable(backup->status()));
            QVERIFY(!offsets.isEmpty());
            for(auto at:offsets) QCOMPARE(at,quint32(torn.size()));
            bridge.stop();
        }

        // No network. Verify exported ZIP entries against the original FAT bytes,
        // including the damaged block and the zero-length file.
        AutopilotBridge offline(nullptr,root);
        auto *archive=qobject_cast<SdBackupTransfer*>(offline.sdBackup());
        QVERIFY(archive);
        QTRY_VERIFY(!archive->busy() && archive->available());
        QFile zip(folder.filePath("analysis.zip"));
        archive->exportZip(QUrl::fromLocalFile(zip.fileName()));
        QTRY_VERIFY(!archive->busy());
        QVERIFY2(zip.open(QIODevice::ReadOnly),qPrintable(archive->status()));
        const auto bytes=zip.readAll();
        QVERIFY(bytes.startsWith("PK\003\004"));
        QCOMPARE(bytes.count("PK\001\002"),4);
        for(QByteArray name:{"OBP/MEDIA.ID","OBP/00000001.OBP","OBP/0000000A.BBX","OBP/0000000F.BBX"}) {
            QByteArray source(2048,0);
            int length=backup_fixture_read(("0:/"+name).constData(),source.data(),unsigned(source.size()));
            QVERIFY(length>=0);
            source.resize(length);
            if(name.endsWith("0A.BBX")) QCOMPARE(source,torn);
            if(name.endsWith("0F.BBX")) QCOMPARE(length,0);
            if(name.endsWith(".OBP")) QCOMPARE(length,120);
            if(name.endsWith(".ID")) QCOMPARE(length,16);
            const auto header=bytes.indexOf(name)-30;
            QVERIFY(header>=0);
            QCOMPARE(bytes.mid(header,4),QByteArray("PK\003\004"));
            QCOMPARE(AutopilotWire::get16(bytes,int(header+8)),0); // STORED
            QCOMPARE(AutopilotWire::get16(bytes,int(header+26)),name.size());
            const auto extra=AutopilotWire::get16(bytes,int(header+28));
            QCOMPARE(bytes.mid(header+30+name.size()+extra,length),source);
        }
        QVERIFY(!bytes.contains("NOTES.TXT") && !bytes.contains("private notes"));
        QVERIFY(!bytes.contains("00000010.BBX") && !bytes.contains("outside OBP"));
    }
};
QTEST_GUILESS_MAIN(SdBackupSyncTest)
#include "sd_backup_sync_test.moc"
