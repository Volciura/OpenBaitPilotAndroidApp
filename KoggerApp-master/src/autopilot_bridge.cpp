#include "autopilot_bridge.h"
#include "bridge_wifi.h"
#include "autopilot_wire.h"
#include <QRandomGenerator>
#include <QSettings>
#include <QNetworkDatagram>
#include <cmath>
#include <cstring>

namespace {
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
AutopilotBridge::AutopilotBridge(QObject *parent) : QObject(parent), profile_(defaults) {
    QSettings settings;
    settings.beginGroup("OpenBaitPilot/profile");
    for (auto it = profile_.begin(); it != profile_.end(); ++it)
        it.value() = settings.value(it.key(), it.value());
    if (!valid(profile_)) profile_ = defaults;
    protocolClock_.start();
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
    shownLake_=-1;
    if(!waypoints_.isEmpty()) { waypoints_.clear(); emit waypointsChanged(); }
}
void AutopilotBridge::newSession() {
    publishNavigationState(true);
    resetAnchor();
    clearWaypoints(); incoming_.clear(); stagedPoints_.clear(); dropping_=false;
    handshaken_=false; sequence_=0;
    const quint32 previous=session_;
    do { session_=QRandomGenerator::global()->generate(); } while(!session_ || session_==previous);
    setStatus(QStringLiteral("Согласование протокола STM32…"));
    request(1);
}
void AutopilotBridge::request(quint8 type,const QByteArray &payload) {
    pendingType_=type; ++sequence_;
    const quint32 stamp=mcuTime_+quint32(protocolClock_.elapsed()-mcuSyncAt_);
    pending_=AutopilotWire::frame(type,session_,sequence_,payload,stamp);
    sentAt_=protocolClock_.elapsed(); retries_=0;
    sendPending();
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
        if(now-sentAt_<1000) return;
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
    if(waypoints_!=stagedPoints_) { waypoints_=stagedPoints_; emit waypointsChanged(); }
    nextCycleAt_=protocolClock_.elapsed()+5000;
    setStatus(QStringLiteral("Точки текущего озера: %1").arg(waypoints_.size()));
}

void AutopilotBridge::sendPending() {
    uint8_t batch[OBP_TUNNEL_BATCH_MAX];
    size_t n=obp_tunnel_pack(reinterpret_cast<const uint8_t*>(pending_.constData()),
        pending_.size(),++transferId_,255,190,1,1,&mavSequence_,batch);
    socket_.writeDatagram(reinterpret_cast<const char*>(batch),n,
        QHostAddress(profile_.value("host").toString()),quint16(profile_.value("port").toUInt()));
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
