#include "autopilot_bridge.h"
#include "fishing_sync.h"
#include "bridge_wifi.h"
#include "autopilot_wire.h"
#include <QRandomGenerator>
#include <QDir>
#include <QSettings>
#include <QNetworkDatagram>
#include <cmath>
#include <cstring>

namespace {
enum Command : quint8 { StopScan=7, GetNavigation=9, SetNavigation=10, StartSmartScan=11, GetManeuver=12 };
constexpr qint64 commandTimeoutMs=2000;
constexpr qint64 syncLifetimeMs=6500; // normal polling period plus one response window
constexpr quint8 navigationMask=15;

bool number(const QVariant &value,double lo,double hi,double &out) {
    switch(value.typeId()) {
    case QMetaType::Double: case QMetaType::Float:
    case QMetaType::Int: case QMetaType::UInt:
    case QMetaType::LongLong: case QMetaType::ULongLong:
    case QMetaType::UChar: case QMetaType::UShort: break;
    default: return false;
    }
    out=value.toDouble();
    return std::isfinite(out) && out>=lo && out<=hi;
}
bool appendFloat(QByteArray &out,const QVariant &field,double lo,double hi) {
    double parsed;
    if(!number(field,lo,hi,parsed)) return false;
    float value=float(parsed);
    quint32 bits;
    std::memcpy(&bits,&value,4);
    AutopilotWire::put32(out,bits);
    return true;
}
bool appendPoint(QByteArray &out,const QVariantMap &point) {
    double lat,lon;
    if(!number(point.value("latitude"),-85,85,lat) ||
       !number(point.value("longitude"),-180,180,lon)) return false;
    AutopilotWire::put32(out,quint32(qRound(lat*1e7)));
    AutopilotWire::put32(out,quint32(qRound(lon*1e7)));
    return true;
}
float getFloat(const QByteArray &data,int offset) {
    const quint32 bits=AutopilotWire::get32(data,offset);
    float value;
    std::memcpy(&value,&bits,4);
    return value;
}
QVariantMap parseNavigation(const QByteArray &data) {
    using namespace AutopilotWire;
    if(data.size()!=48 || data[0]!=1 || quint8(data[3])!=navigationMask ||
       (quint8(data[1])&~navigationMask) || quint8(data[2])>1 ||
       quint8(data[16])>2 || quint8(data[17])>1 || quint8(data[18])>3 || quint8(data[19])>1)
        return {};
    const double latitude=qint32(get32(data,4))/1e7, longitude=qint32(get32(data,8))/1e7;
    const float margin=getFloat(data,12), heading=getFloat(data,44);
    if(std::abs(latitude)>85 || std::abs(longitude)>180 ||
       !(margin>=.25f && margin<=10) || !(std::isnan(heading) || (heading>=0 && heading<360))) return {};
    for(int i=20;i<=32;i+=4)
        if(!std::isfinite(getFloat(data,i)) || getFloat(data,i)<0) return {};
    return {{"flags",int(quint8(data[1]))},{"anglerKnown",bool(data[2])},
        {"supportedMask",int(quint8(data[3]))},{"latitude",latitude},{"longitude",longitude},
        {"marginM",margin},{"lineStatus",int(quint8(data[16]))},{"scanActive",bool(data[17])},
        {"mode",int(quint8(data[18]))},{"rcOk",bool(data[19])},
        {"lengthM",getFloat(data,20)},{"minStepM",getFloat(data,24)},
        {"maxStepM",getFloat(data,28)},{"shortfallM",getFloat(data,32)},
        {"learnedTurns",get32(data,36)},{"rejectedTurns",get32(data,40)},
        {"headingValid",std::isfinite(heading)},
        {"correctedHeadingDeg",std::isfinite(heading)?QVariant(heading):QVariant()}};
}
QVariantMap parseManeuver(const QByteArray &data) {
    using namespace AutopilotWire;
    if(data.size()!=54 || data[0]!=1 || !data[1] || quint8(data[1])>64 ||
       quint8(data[2])>2 || quint8(data[3])>3) return {};
    return {{"count",int(quint8(data[1]))},{"load",int(quint8(data[2]))},
        {"valid",bool(data[3]&1)},{"courseValid",bool(data[3]&2)},
        {"timestampMs",get32(data,4)},{"fixMs",get32(data,8)},{"sequence",get32(data,12)},
        {"imuMs",get32(data,16)},{"latitude",qint32(get32(data,20))/1e7},
        {"longitude",qint32(get32(data,24))/1e7},{"speedMps",getFloat(data,28)},
        {"courseDeg",getFloat(data,32)},{"headingDeg",getFloat(data,36)},
        {"yawRateDps",getFloat(data,40)},{"hdop",getFloat(data,44)},
        {"motorUs",get16(data,48)},{"rudderUs",get16(data,50)},{"hopperUs",get16(data,52)}};
}
const QVariantMap defaults {
    {"host", "10.0.0.10"}, {"port", 14445},
    {"cruisePercent", 30}, {"arrivalRadiusM", 3},
    {"maxDistanceM", 300}, {"linkTimeoutS", 5},
    {"lowBatteryV", 10.5}, {"returnOnLoss", true}
};
bool valid(const QVariantMap &p) {
    QHostAddress host;
    if (!host.setAddress(p.value("host").toString()) ||
        host.protocol() != QAbstractSocket::IPv4Protocol || host.isNull() ||
        host.isMulticast() || host == QHostAddress(QHostAddress::Broadcast)) return false;
    const auto within = [&](const char *key, double lo, double hi, bool integer) {
        bool ok = false;
        double v = p.value(key).toDouble(&ok);
        return ok && std::isfinite(v) && v >= lo && v <= hi &&
               (!integer || std::floor(v) == v);
    };
    return within("port", 1, 65535, true) && p.value("port").toInt() != 14444 &&
           within("cruisePercent", 0, 100, true) && within("arrivalRadiusM", 1, 50, true) &&
           within("maxDistanceM", 10, 5000, true) && within("linkTimeoutS", 1, 60, true) &&
           within("lowBatteryV", 5, 60, false) && p.contains("returnOnLoss");
}
}
AutopilotBridge::AutopilotBridge(QObject *parent,QString logRoot) : QObject(parent), logs_(logRoot),
    backup_(logRoot.isEmpty()?QString():QDir(logRoot).filePath("SdBackups")), profile_(defaults) {
    QSettings settings;
    settings.beginGroup("OpenBaitPilot/profile");
    for (auto it = profile_.begin(); it != profile_.end(); ++it)
        it.value() = settings.value(it.key(), it.value());
    if (!valid(profile_)) profile_ = defaults;
    protocolClock_.start();
    connect(&logs_,&BoatLogTransfer::requestReady,this,&AutopilotBridge::pumpLogs);
    connect(&backup_,&SdBackupTransfer::requestReady,this,&AutopilotBridge::pumpLogs);
    connect(&backup_,&SdBackupTransfer::cancelled,this,[this] {
        if(logPending()) pending_.clear();
    });
    connect(&logs_,&BoatLogTransfer::cancelled,this,[this] {
        if(logPending()) pending_.clear();
    });
    connect(this,&AutopilotBridge::homeAnchorChanged,this,&AutopilotBridge::navigationWritableChanged);
    connect(this,&AutopilotBridge::navigationProfileChanged,this,&AutopilotBridge::navigationWritableChanged);
    protocolTimer_.setInterval(100);
    connect(&protocolTimer_, &QTimer::timeout, this, &AutopilotBridge::protocolTick);
    timer_.setInterval(20000);
    connect(&timer_, &QTimer::timeout, this, &AutopilotBridge::subscribe);
    connect(&socket_, &QUdpSocket::readyRead, this, [this] {
        while (socket_.hasPendingDatagrams()) {
            auto packet = socket_.receiveDatagram();
            if (packet.senderAddress() != QHostAddress(profile_.value("host").toString()) ||
                packet.senderPort() != profile_.value("port").toUInt() || packet.data().isEmpty()) continue;
            receivedBytes_ += packet.data().size();
            consumeMavlink(packet.data());
        }
    });
    connect(&socket_, &QUdpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        setStatus(QStringLiteral("Ошибка UDP: ") + socket_.errorString());
    });
}
void AutopilotBridge::setStatus(const QString &value) {
    status_ = value;
    emit statusChanged();
}
bool AutopilotBridge::saveProfile(const QVariantMap &values) {
    if (!valid(values)) {
        setStatus(QStringLiteral("Проверьте IPv4, порт (не 14444) и диапазоны параметров."));
        return false;
    }
    stop();
    QSettings settings;
    settings.beginGroup("OpenBaitPilot/profile");
    for (auto it = defaults.begin(); it != defaults.end(); ++it)
        settings.setValue(it.key(), values.value(it.key()));
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        setStatus(QStringLiteral("Не удалось сохранить профиль."));
        return false;
    }
    profile_ = values;
    emit profileChanged();
    setStatus(QStringLiteral("Сохранено на телефоне. В STM32 не передано."));
    return true;
}
void AutopilotBridge::start() {
    stop();
    receivedBytes_ = 0;
    lastRx_.invalidate();
    if (!socket_.bind(QHostAddress(QHostAddress::AnyIPv4), 0) || !bindBridgeWifi(socket_.socketDescriptor())) {
        socket_.close();
        setStatus(QStringLiteral("Нет доступного Wi-Fi. Подключитесь к сети моста и повторите."));
        return;
    }
    timer_.start();
    subscribe();
    if (running()) { protocolTimer_.start(); newSession(); }
}
void AutopilotBridge::stop() {
    resetNavigationProfile();
    publishNavigationState(true);
    resetAnchor();
    protocolTimer_.stop();
    mavParser_={}; tunnelRx_={};
    incoming_.clear(); pending_.clear(); stagedPoints_.clear();
    handshaken_=false; dropping_=false; clearWaypoints();
    timer_.stop();
    socket_.close();
    setStatus(QStringLiteral("Отключено. Профиль подключения хранится на телефоне."));
}
void AutopilotBridge::subscribe() {
    // Empty registration is consumed by the bridge and never reaches STM32 UART.
    if (!bindBridgeWifi(socket_.socketDescriptor())) {
        stop();
        setStatus(QStringLiteral("Wi-Fi потерян. Подключитесь и повторите подключение."));
        return;
    }
    if (socket_.writeDatagram(QByteArray(), QHostAddress(profile_.value("host").toString()),
                              quint16(profile_.value("port").toUInt())) < 0) {
        setStatus(QStringLiteral("Ошибка отправки: ") + socket_.errorString());
    } else if (!lastRx_.isValid() || lastRx_.elapsed() > 60000) {
        setStatus(QStringLiteral("Ожидание данных STM32. Отправка UDP не подтверждает связь."));
    }
}

void AutopilotBridge::clearWaypoints() {
    if(fishing_) fishing_->observe(-1,{});
    shownLake_=-1;
    if(!waypoints_.isEmpty()) { waypoints_.clear(); emit waypointsChanged(); }
}
void AutopilotBridge::newSession() {
    resetNavigationProfile();
    publishNavigationState(true);
    resetAnchor();
    clearWaypoints(); incoming_.clear(); stagedPoints_.clear(); dropping_=false;
    handshaken_=false; sequence_=0;
    const quint32 previous=session_;
    do { session_=QRandomGenerator::global()->generate(); } while(!session_ || session_==previous);
    setStatus(QStringLiteral("Согласование протокола STM32…"));
    request(1);
}
bool AutopilotBridge::request(quint8 type,const QByteArray &payload) {
    pendingType_=type; ++sequence_;
    // Independent millisecond clocks can quantize a fresh timestamp one tick
    // into the future. Round down for explicit actions without extending age.
    const bool action=type==StopScan || type==SetNavigation || type==StartSmartScan;
    const quint32 stamp=mcuTime_+quint32(protocolClock_.elapsed()-mcuSyncAt_)-(action?1U:0U);
    pending_=AutopilotWire::frame(type,session_,sequence_,payload,stamp);
    sentAt_=protocolClock_.elapsed(); retries_=0;
    const bool sent=sendPending();
    if(navigationSupported_ && type==2) emit navigationWritableChanged();
    return sent;
}
bool AutopilotBridge::fishingPending() const {
    return fishing_ && !pending_.isEmpty() &&
           (pendingType_==FishingSync::Info || pendingType_==FishingSync::Read);
}
void AutopilotBridge::pumpFishing(qint64 now) {
    if(!fishing_ || !pending_.isEmpty() || !commandReady() || logs_.active() || backup_.active()) return;
    QByteArray payload;
    const auto type=fishing_->next(now,payload);
    if(type && !request(type,payload)) {
        pending_.clear();
        fishing_->timeout(now);
    }
}
bool AutopilotBridge::logPending() const {
    return !pending_.isEmpty() &&
        (fishingPending() || pendingType_==BoatLogTransfer::Info || pendingType_==BoatLogTransfer::Read ||
         pendingType_==SdBackupTransfer::List || pendingType_==SdBackupTransfer::Read);
}
bool AutopilotBridge::downloadLogs() {
    return running() && handshaken_ && !backup_.active() && logs_.start();
}
bool AutopilotBridge::downloadBackup() {
    return running() && handshaken_ && !logs_.active() && backup_.start();
}
void AutopilotBridge::pumpLogs() {
    if((!logs_.ready() && !backup_.ready()) || !commandReady() || !pending_.isEmpty() ||
       protocolClock_.elapsed()>=nextCycleAt_) return;
    const bool backup=backup_.ready();
    if(!request(quint8(backup?backup_.command():logs_.command()),backup?backup_.payload():logs_.payload())) {
        pending_.clear();
        logs_.interrupt();
        backup_.interrupt();
    }
}
bool AutopilotBridge::navigationBusy() const {
    return !pending_.isEmpty() && (pendingType_==StopScan || pendingType_==GetNavigation ||
           pendingType_==SetNavigation || pendingType_==StartSmartScan || pendingType_==GetManeuver);
}
bool AutopilotBridge::commandReady() const {
    return running() && handshaken_ && (pending_.isEmpty() || logPending()) && !homeAnchorBusy() &&
           lastRx_.isValid() && lastRx_.elapsed()<=syncLifetimeMs;
}
bool AutopilotBridge::navigationWritable() const {
    return commandReady() && navigationSupported_ && navigationSaveMode_;
}
void AutopilotBridge::resetNavigationProfile() {
    if(fishing_) fishing_->disconnectBoat();
    logs_.interrupt();
    backup_.interrupt();
    const int interrupted=navigationBusy()?pendingType_:0;
    handshaken_=navigationSupported_=navigationSaveMode_=false;
    pending_.clear();
    navigationProfile_.clear();
    emit navigationProfileChanged();
    if(interrupted) emit navigationCommandFinished(interrupted,-1);
}
bool AutopilotBridge::sendNavigation(quint8 type,const QByteArray &payload) {
    if(!commandReady()) return false;
    // An explicit operation supersedes a pending read. Any late reply
    // has the old sequence. The same verified offset can be requested again.
    if(logPending()) pending_.clear();
    if(!request(type,payload)) { pending_.clear(); return false; }
    emit navigationProfileChanged();
    return true;
}
bool AutopilotBridge::requestNavigationProfile() {
    return sendNavigation(GetNavigation);
}
bool AutopilotBridge::requestManeuver(int newestOffset) {
    if(!navigationSupported_ || newestOffset<0 || newestOffset>=64) return false;
    return sendNavigation(GetManeuver,QByteArray(1,char(newestOffset)));
}
bool AutopilotBridge::setNavigationProfile(const QVariantMap &values) {
    double flags;
    if(!navigationWritable() || !number(values.value("flags"),0,navigationMask,flags) ||
       std::floor(flags)!=flags || values.value("anglerKnown").typeId()!=QMetaType::Bool) return false;
    const bool known=values.value("anglerKnown").toBool();
    if((int(flags)&8) && !known) return false;
    QByteArray payload;
    payload.append(char(1)).append(char(flags)).append(char(known)).append(char(0));
    if(known) {
        if(!appendPoint(payload,values)) return false;
    } else payload.append(QByteArray(8,0));
    if(!appendFloat(payload,values.value("marginM"),.25,10)) return false;
    return sendNavigation(SetNavigation,payload);
}
bool AutopilotBridge::startSmartScan(const QVariantList &corners,const QVariantMap &profile) {
    if(!commandReady() || !navigationSupported_ || corners.size()!=4) return false;
    const QVariantList bands=profile.value("bands").toList();
    double age;
    if(bands.isEmpty() || bands.size()>8 || !number(profile.value("oldestAgeMs"),0,30000,age) ||
       std::floor(age)!=age) return false;
    QByteArray payload;
    payload.append(char(1)).append(char(bands.size()));
    AutopilotWire::put16(payload,quint16(age));
    for(const auto &point:corners) if(!appendPoint(payload,point.toMap())) return false;
    if(!appendFloat(payload,profile.value("beamDeg"),1,150) ||
       !appendFloat(payload,profile.value("samplesHz"),.1,500) ||
       !appendFloat(payload,profile.value("maxSpeedMps"),.1,15) ||
       !appendFloat(payload,profile.value("turnRadiusM"),.001,5000) ||
       !appendFloat(payload,profile.value("maxLengthM"),.001,640000)) return false;
    for(const auto &item:bands) {
        const QVariantMap band=item.toMap();
        if(!appendFloat(payload,band.value("depthM"),.1,1000) ||
           !appendFloat(payload,band.value("quality"),.5,1) ||
           !appendFloat(payload,band.value("missedFraction"),0,1)) return false;
    }
    return sendNavigation(StartSmartScan,payload);
}
bool AutopilotBridge::stopScan() { return sendNavigation(StopScan); }
void AutopilotBridge::handleNavigationReply(quint16 result,const QByteArray &data,quint32 time) {
    if(protocolClock_.elapsed()-sentAt_>commandTimeoutMs) { newSession(); return; }
    const int type=pendingType_;
    QVariantMap sample;
    if(type==GetNavigation && !result) {
        const auto profile=parseNavigation(data);
        if(profile.isEmpty()) return; // ignore malformed replies without renewing the clock
        navigationProfile_=profile;
        navigationSupported_=true;
        navigationSaveMode_=profile.value("mode").toInt()==2 && profile.value("rcOk").toBool();
    } else if(type==GetManeuver && !result) {
        sample=parseManeuver(data);
        if(sample.isEmpty()) return;
    } else if(!data.isEmpty()) return;
    else if(type==GetNavigation) {
        // Older firmware answers AP_BAD_COMMAND. Preserve normal synchronization.
        navigationSupported_=false;
        navigationProfile_.clear();
    }
    mcuTime_=time; mcuSyncAt_=protocolClock_.elapsed();
    pending_.clear(); lastRx_.start();
    const bool readBack=type==SetNavigation && !result;
    const bool readSent=readBack && request(GetNavigation);
    if(readBack && !readSent) pending_.clear();
    emit navigationProfileChanged();
    if(!sample.isEmpty()) emit maneuverReceived(sample);
    emit navigationCommandFinished(type,result);
    if(readBack && !readSent) emit navigationCommandFinished(GetNavigation,-1);
}
void AutopilotBridge::beginPoints() {
    pointIndex_=0; cycleLake_=-1; stagedPoints_.clear(); request(5,QByteArray(1,0));
}
void AutopilotBridge::readAnchor() {
    QByteArray payload; AutopilotWire::put16(payload,65); request(2,payload);
}
void AutopilotBridge::beginCycle() {
    if(anchorSupported_) readAnchor(); else beginPoints();
}
void AutopilotBridge::resetAnchor() {
    const bool uncertain=homeAnchorBusy();
    anchorPhase_=AnchorIdle; anchorSupported_=anchorKnown_=anchorSaveMode_=false;
    anchorStatus_=uncertain?QStringLiteral("Связь прервана. Сохранение не подтверждено; проверьте настройку после подключения."):
        QStringLiteral("Подключитесь, чтобы прочитать настройку кораблика.");
    emit homeAnchorChanged();
}
void AutopilotBridge::finishAnchor(const QString &message) {
    anchorPhase_=AnchorIdle; anchorStatus_=message;
    nextCycleAt_=protocolClock_.elapsed()+1000;
    emit homeAnchorChanged();
}
bool AutopilotBridge::setHomeAnchorEnabled(bool enabled) {
    if(!homeAnchorWritable()) {
        anchorStatus_=QStringLiteral("Для изменения подключитесь к кораблику и переведите SWC в Save.");
        emit homeAnchorChanged(); return false;
    }
    if(logPending()) pending_.clear();
    anchorRequested_=enabled; anchorPhase_=AnchorQueued; anchorStartedAt_=protocolClock_.elapsed();
    anchorStatus_=QStringLiteral("Проверка режима кораблика…");
    emit homeAnchorChanged(); return true;
}
void AutopilotBridge::handleAnchorFrame(quint16 result,const QByteArray &data) {
    using namespace AutopilotWire;
    if(result) {
        pending_.clear(); anchorKnown_=false; anchorSaveMode_=false;
        finishAnchor(result==1?QStringLiteral("Настройка не изменена: переведите SWC в Save."):
            QStringLiteral("Не удалось подтвердить настройку кораблика (код %1).").arg(result));
        return;
    }
    if(pendingType_==2) {
        if(data.size()!=18 || get16(data,0)!=65) return;
        const quint32 bits=get32(data,2); float value; std::memcpy(&value,&bits,4);
        if(value!=0 && value!=1) return;
        anchorEnabled_=value==1; anchorKnown_=true; pending_.clear(); lastRx_.start();
        if(anchorPhase_==AnchorReadBack) {
            if(anchorEnabled_!=anchorRequested_) {
                finishAnchor(QStringLiteral("Кораблик вернул другое значение. Повторите изменение в Save.")); return;
            }
            anchorPhase_=AnchorWaitStorage;
            anchorStatus_=QStringLiteral("Применено. Ожидание сохранения в памяти кораблика…");
        }
        emit homeAnchorChanged();
        if(anchorPhase_!=AnchorQueued) request(4);
        return;
    }
    if(pendingType_==3) {
        if(!data.isEmpty() || anchorPhase_!=AnchorSet) return;
        pending_.clear(); lastRx_.start(); anchorPhase_=AnchorReadBack; readAnchor(); return;
    }
    if(data.size()!=58) return;
    pending_.clear(); lastRx_.start();
    // Save + live RC + no mission. The MCU checks these again on SET_SETTINGS.
    anchorSaveMode_=quint8(data[0])==2 && data[1] && quint8(data[3])==0 && !data[7];
    navigationSaveMode_=anchorSaveMode_;
    const quint32 generation=get32(data,8);
    if(anchorPhase_==AnchorCheckMode) {
        if(!anchorSaveMode_) {
            finishAnchor(QStringLiteral("Настройка не изменена: переведите SWC в Save.")); return;
        }
        anchorGeneration_=generation;
        QByteArray payload; put16(payload,1); put16(payload,65);
        const float value=anchorRequested_?1.f:0.f; quint32 bits; std::memcpy(&bits,&value,4); put32(payload,bits);
        anchorPhase_=AnchorSet; anchorStatus_=QStringLiteral("Передача настройки кораблику…");
        emit homeAnchorChanged(); request(3,payload); return;
    }
    if(anchorPhase_==AnchorWaitStorage) {
        if(quint8(data[5])==10) {
            finishAnchor(QStringLiteral("Применено, но память кораблика недоступна. После выключения значение может потеряться.")); return;
        }
        if(!data[6] && quint8(data[5])==0 && generation!=anchorGeneration_) {
            finishAnchor(QStringLiteral("Сохранено в кораблике.")); return;
        }
        anchorStatus_=anchorSaveMode_?QStringLiteral("Применено. Ожидание сохранения в памяти кораблика…"):
            QStringLiteral("Применено. Верните SWC в Save для сохранения в памяти.");
        nextCycleAt_=protocolClock_.elapsed()+250;
    } else if(anchorPhase_==AnchorIdle) {
        if(anchorStatus_.startsWith(QStringLiteral("Чтение")))
            anchorStatus_=QStringLiteral("Настройка прочитана из кораблика.");
        beginPoints();
    }
    emit homeAnchorChanged();
}
void AutopilotBridge::protocolTick() {
    const qint64 now=protocolClock_.elapsed();
    navigation_.tick(uint32_t(now));
    publishNavigationState();
    if(homeAnchorBusy() && now-anchorStartedAt_>10000) {
        pending_.clear(); anchorKnown_=false;
        finishAnchor(QStringLiteral("Сохранение не подтверждено. Подключитесь и проверьте значение."));
    }
    if(!pending_.isEmpty()) {
        // No retry of an explicit operation, including a scan after app resume.
        if(navigationBusy()) {
            if(now-sentAt_>=commandTimeoutMs) newSession();
            return;
        }
        if(now-sentAt_<1000) return;
        // Optional discovery must never force reconnection to older firmware.
        if(fishingPending() && (retries_>=1 || now-sentAt_>3000)) {
            pending_.clear();
            fishing_->timeout(now);
            return;
        }
        // Clear old markers on a suspended app or after unsuccessful retries.
        if(now-sentAt_>3000 || retries_>=2) { newSession(); return; }
        ++retries_; sentAt_=now;
        sendPending();
    } else if(anchorPhase_==AnchorQueued) {
        anchorPhase_=AnchorCheckMode; request(4);
    } else if(now>=nextCycleAt_) {
        if(lastRx_.isValid() && lastRx_.elapsed()>8000) { newSession(); return; }
        if(anchorPhase_==AnchorWaitStorage) request(4);
        else if(handshaken_) beginCycle(); else newSession();
    } else {
        pumpLogs();
        pumpFishing(now);
    }
}
void AutopilotBridge::consume(const QByteArray &bytes) {
    const qint64 now=protocolClock_.elapsed();
    if(!incoming_.isEmpty() && now-lastByteAt_>100) { incoming_.clear(); dropping_=true; }
    lastByteAt_=now;
    for(unsigned char byte : bytes) {
        if(byte) {
            if(dropping_) continue;
            if(incoming_.size()>=384) { incoming_.clear(); dropping_=true; }
            else incoming_.append(char(byte));
        } else {
            if(!dropping_ && !incoming_.isEmpty()) handleFrame(AutopilotWire::decode(incoming_));
            incoming_.clear(); dropping_=false;
        }
    }
    emit statusChanged();
}
void AutopilotBridge::handleFrame(const QByteArray &b) {
    using namespace AutopilotWire;
    if(pending_.isEmpty() || b.size()<22 || quint8(b[0])!=1 ||
       get16(b,2)!=b.size()-20 || get32(b,b.size()-4)!=crc32(b.first(b.size()-4)) ||
       get32(b,4)!=session_ || get32(b,8)!=sequence_ || quint8(b[1])!=(pendingType_|0x80)) return;
    const quint16 result=get16(b,16);
    const QByteArray data=b.mid(18,b.size()-22);
    if(logPending()) {
        const auto type=pendingType_;
        pending_.clear();
        // Read requests can be retried and answered from the STM32 cache.
        // Do not use a cached timestamp to set a control-command clock.
        lastRx_.start();
        if(type==FishingSync::Info || type==FishingSync::Read)
            fishing_->receive(type,result,data,protocolClock_.elapsed());
        else if(type==SdBackupTransfer::List || type==SdBackupTransfer::Read)
            backup_.receive(type,result,data);
        else logs_.receive(type,result,data);
        return;
    }
    if(navigationBusy()) { handleNavigationReply(result,data,get32(b,12)); return; }
    mcuTime_=get32(b,12); mcuSyncAt_=protocolClock_.elapsed();
    if(pendingType_==1) {
        if(result || data.size()!=8 || get32(data,0)<1 || get32(data,0)>3) {
            pending_.clear(); clearWaypoints(); handshaken_=false; nextCycleAt_=protocolClock_.elapsed()+5000;
            setStatus(QStringLiteral("Несовместимый протокол STM32.")); return;
        }
        anchorSupported_=get32(data,0)>=3 && get16(data,4)>=65 && (get16(data,6)&1);
        anchorStatus_=anchorSupported_?QStringLiteral("Чтение настройки кораблика…"):
            QStringLiteral("Для настройки якоря обновите прошивку STM32.");
        emit homeAnchorChanged();
        lastRx_.start(); handshaken_=true; pending_.clear(); beginCycle(); return;
    }
    if(result==8) { newSession(); return; } // MCU reboot or another client's session.
    if(pendingType_==2 || pendingType_==3 || pendingType_==4) { handleAnchorFrame(result,data); return; }
    if(result) {
        pending_.clear(); clearWaypoints(); stagedPoints_.clear(); nextCycleAt_=protocolClock_.elapsed()+2000;
        if(navigationSupported_) emit navigationWritableChanged();
        setStatus(result==4?QStringLiteral("Автопилот ещё не выбрал озеро."):QStringLiteral("Не удалось получить точки STM32."));
        return;
    }
    if(data.size()!=12 || quint8(data[0])>=10 || quint8(data[1])!=pointIndex_ ||
       quint8(data[2])>1 || quint8(data[3])>2) return;
    const int lake=quint8(data[0]);
    if(cycleLake_<0) cycleLake_=lake;
    if(lake!=cycleLake_) { clearWaypoints(); pending_.clear(); beginPoints(); return; }
    if(shownLake_>=0 && shownLake_!=lake) clearWaypoints();
    if(data[2]) {
        const double lat=qint32(get32(data,4))/1e7, lon=qint32(get32(data,8))/1e7;
        if(std::abs(lat)>85 || std::abs(lon)>180) return;
        stagedPoints_.append(QVariantMap{{"number",pointIndex_},{"latitude",lat},{"longitude",lon},
            {"approachSide",quint8(data[3])},{"label",pointIndex_==0?QStringLiteral("Home"):QString::number(pointIndex_)}});
    }
    lastRx_.start(); pending_.clear();
    if(++pointIndex_<10) { request(5,QByteArray(1,char(pointIndex_))); return; }
    shownLake_=cycleLake_;
    // A lake without Home is a RAM draft, possibly reusing a populated lake slot.
    if(fishing_) {
        const bool hasHome=!stagedPoints_.isEmpty() &&
            stagedPoints_.first().toMap().value("number").toInt()==0;
        fishing_->observe(hasHome?shownLake_:-1,stagedPoints_);
    }
    if(waypoints_!=stagedPoints_) { waypoints_=stagedPoints_; emit waypointsChanged(); }
    nextCycleAt_=protocolClock_.elapsed()+5000;
    if(navigationSupported_) emit navigationWritableChanged();
    setStatus(QStringLiteral("Точки текущего озера: %1").arg(waypoints_.size()));
}

bool AutopilotBridge::sendPending() {
    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
    size_t n=obp_tunnel_pack(reinterpret_cast<const uint8_t*>(pending_.constData()),
        pending_.size(),++transferId_,255,190,1,1,&mavSequence_,batch);
    return n && socket_.writeDatagram(reinterpret_cast<const char*>(batch),n,
        QHostAddress(profile_.value("host").toString()),quint16(profile_.value("port").toUInt()))==qint64(n);
}
void AutopilotBridge::consumeMavlink(const QByteArray &bytes) {
    const uint32_t now=uint32_t(protocolClock_.elapsed());
    for(unsigned char byte: bytes) {
        size_t n=obp_mav_feed(&mavParser_,byte,now);
        if(!n || mavParser_.bytes[5]!=1 || mavParser_.bytes[6]!=1) continue;
        const auto *frame=mavParser_.bytes;
        if(frame[7]==0x81 && frame[8]==1 && frame[9]==0) {
            size_t length=obp_tunnel_accept(&tunnelRx_,frame,255,190,now);
            if(length) {
                incoming_.clear(); dropping_=false;
                consume(QByteArray(reinterpret_cast<const char*>(tunnelRx_.bytes),int(length)));
            }
        } else if (handshaken_) {
            const bool accepted = navigation_.feed(frame, now);
            publishNavigationState();
            if (accepted) emit navigationFrame(QByteArray(reinterpret_cast<const char*>(frame),int(n)));
        }
    }
    emit statusChanged();
}

void AutopilotBridge::publishNavigationState(bool reset) {
    if (reset) navigation_.reset();
    const unsigned state = unsigned(navigation_.position) | unsigned(navigation_.speed) << 1 |
        unsigned(navigation_.heading) << 2 | unsigned(navigation_.transport) << 3;
    if (reset || state != publishedNavigationState_) {
        publishedNavigationState_ = state;
        emit navigationStateChanged(navigation_.position, navigation_.speed, navigation_.heading, navigation_.transport);
    }
}
