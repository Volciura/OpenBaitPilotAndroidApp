#include "fishing_sync.h"
#include "autopilot_wire.h"
#include "fishing_journal.h"

#include <QDateTime>
#include <QSettings>
#include <QTimeZone>
#include <cstring>
#include <cmath>

using namespace AutopilotWire;

namespace {
bool point(const QByteArray &r, int offset, QVariantMap &out, const char *lat, const char *lon) {
    const double x = qint32(get32(r,offset))/1e7, y = qint32(get32(r,offset+4))/1e7;
    if (std::abs(x)>90 || std::abs(y)>180) return false;
    out[lat]=x;
    out[lon]=y;
    return true;
}

QVariantMap decodeRecord(const QByteArray &r, quint32 number) {
    if (r.size()!=64 || !r.startsWith("FEV1") || get32(r,8)!=number ||
        crc32(r.first(60))!=get32(r,60)) return {};
    const int kind=quint8(r[4]), flags=quint8(r[5]), lake=quint8(r[6]), slot=quint8(r[7]);
    if ((kind!=1 && kind!=2) || flags>31 || (lake>9 && !(flags&4)) ||
        slot>9 || (kind==2 && (slot==0 || (flags&4))) || quint8(r[57])>2) return {};
    QVariantMap event{{"kind",kind==1?"save":"drop"},{"lake",lake},{"slot",slot},
                      {"side",int(quint8(r[57]))},{"flags",flags},{"uptimeMs",get32(r,12)},
                      {"fixAgeMs",get32(r,48)},{"satellites",int(quint8(r[56]))}};
    const quint32 bits=get32(r,52);
    float hdop=0;
    static_assert(sizeof(hdop)==sizeof(bits));
    std::memcpy(&hdop,&bits,sizeof(bits));
    if ((flags&16) && std::isfinite(hdop) && hdop>0) event["hdop"]=hdop;
    if (!point(r,32,event,"latitude","longitude")) return {};
    if ((flags&16) && !point(r,24,event,"actualLatitude","actualLongitude")) return {};
    if ((flags&2) && !point(r,40,event,"homeLatitude","homeLongitude")) return {};
    qint64 stamp=0;
    if (flags&1) {
        const quint32 date=get32(r,16), ms=get32(r,20);
        const QDate day(int(date/10000),int(date/100%100),int(date%100));
        // Preserve the record and request the time manually if the GPS clock was wrong.
        // A bad date must not permanently block later events on the same card.
        if (day.isValid() && day.year()>=2000 && day.year()<=2099 && ms<86400000)
            stamp=day.startOfDay(QTimeZone::UTC).toMSecsSinceEpoch()+ms;
        else {
            event["invalidDate"]=date;
            event["invalidMs"]=ms;
        }
    }
    event["utcMs"]=stamp;
    return event;
}
}

FishingSync::FishingSync(FishingJournal &journal) : journal_(journal) {
    visible_=QSettings().value("OpenBaitPilot/fishing/history",false).toBool();
    disconnectBoat();
}

void FishingSync::setHistoryVisible(bool visible) {
    if (visible_==visible) return;
    visible_=visible;
    QSettings().setValue("OpenBaitPilot/fishing/history",visible);
    emit historyVisibleChanged();
}

void FishingSync::observe(int lake, const QVariantList &points) {
    if (lake_!=lake) {
        lake_=lake;
        emit lakeChanged();
    }
    if (lake>=0) {
        if (sampleLake_>=0 && sampleLake_!=lake) {
            temperature_.clear();
            depth_.clear();
        }
        sampleLake_=lake;
        journal_.observeWaypoints(lake,points);
    }
}

void FishingSync::setMessage(const QString &msg) {
    if (msg==status_) return;
    status_=msg;
    emit statusChanged();
}

void FishingSync::finish(qint64 now, const QString &msg, int delay) {
    next_=0;
    due_=now+delay;
    setMessage(msg+warning_);
}

void FishingSync::disconnectBoat() {
    // The sonar has its own channel. A brief loss of the bridge must not erase
    // valid samples. Drop the buffer if a different lake or card appears.
    media_=0;
    warning_.clear();
    observe(-1,{});
    finish(0,tr("Нет связи с корабликом. Журнал доступен на телефоне."),0);
}

void FishingSync::timeout(qint64 now) {
    finish(now,tr("Кораблик не ответил на запрос журнала."),15000);
}

void FishingSync::sample(bool temperature, double value, qint64 utcMs) {
    if (!std::isfinite(value) || (temperature ? (value<0 || value>45) : (value<=0 || value>100))) return;
    auto &list=temperature?temperature_:depth_;
    if (!list.isEmpty() && utcMs<list.last().ms) list.clear();
    if (!list.isEmpty() && utcMs-list.last().ms<500) return;
    // Keep at most half an hour at 2 Hz. Arrival time is only a proxy for sensor time.
    while (!list.isEmpty() && (list.size()>=3600 || utcMs-list.first().ms>1800000)) list.removeFirst();
    list.append({utcMs,value});
}

QVariantMap FishingSync::telemetry(qint64 utcMs) const {
    QVariantMap out;
    if (!utcMs) return out;
    auto add=[&](const QVector<Measurement> &values, const QString &key) {
        const Measurement *best=nullptr;
        for (auto it=values.crbegin(); it!=values.crend(); ++it) {
            if (it->ms<utcMs-5000) break;
            if (it->ms>utcMs+5000) continue;
            if (!best || qAbs(it->ms-utcMs)<qAbs(best->ms-utcMs)) best=&*it;
        }
        if (best) { out[key]=best->value; out[key+"AtMs"]=best->ms; }
    };
    add(temperature_,"waterC");
    add(depth_,"depthM");
    return out;
}

QString FishingSync::cardKey() const {
    return QStringLiteral("%1").arg(media_,16,16,QLatin1Char('0'));
}

quint8 FishingSync::next(qint64 now,QByteArray &request) const {
    request.clear();
    if (now<due_) return 0;
    if (!next_) return Info;
    put32(request,quint32(media_));
    put32(request,quint32(media_>>32));
    put32(request,next_);
    return Read;
}

void FishingSync::receive(quint8 type,quint16 result,const QByteArray &d,qint64 now) {
    const auto invalid=[&] { finish(now,tr("Некорректный ответ журнала. Запросим повторно.")); };
    if (result==8) {
        finish(now,tr("Эта прошивка не поддерживает журнал рыбалки."),60000);
        return;
    }
    if (result) { finish(now,tr("Не удалось прочитать журнал с карты.")); return; }
    if (type==Info) {
        if (d.size()!=24 || d[0]!=1 || get16(d,2)!=64 || quint8(d[1])>4) return invalid();
        warning_.clear();
        media_=qFromLittleEndian<quint64>(d.constData()+4);
        const quint32 last=get32(d,12), dropped=get32(d,16), errors=get32(d,20);
        if (dropped || errors)
            warning_=tr(" Пропущено: %1. Ошибок: %2.").arg(dropped).arg(errors);
        if (!d[1]) { finish(now,tr("Запуск журнала…"),2000); return; }
        if (d[1]==2 || !media_) { finish(now,tr("Карта недоступна. Добавляйте завозы вручную.")); return; }
        if (d[1]>=3) warning_.prepend(tr(" Запись остановлена. Проверьте карту."));
        if (sampleMedia_ && sampleMedia_!=media_) {
            temperature_.clear();
            depth_.clear();
        }
        sampleMedia_=media_;
        const quint32 cursor=journal_.cursor(cardKey());
        if (cursor>last) { finish(now,tr("Журнал карты укорочен. Проверьте историю.")); return; }
        if (cursor==last) { finish(now,tr("Все доступные события загружены.")); return; }
        next_=cursor+1;
        due_=now;
        setMessage(tr("Загрузка событий с карты…")+warning_);
        return;
    }
    if (type!=Read || !next_ || d.size()<20 || d[0]!=1 || d[3] ||
        qFromLittleEndian<quint64>(d.constData()+4)!=media_ || get32(d,12)!=next_) return invalid();
    const quint8 code=d[1], count=d[2];
    const quint32 last=get32(d,16);
    if (count>4 || d.size()!=20+64*count || (code==0)!=(count!=0)) return invalid();
    if (code==2) { due_=now+150; return; }
    if (code==5) { finish(now,tr("Дочитаем журнал после рейса."),3000); return; }
    if (code==1 && next_>last) { finish(now,tr("Все доступные события загружены.")); return; }
    if (code==3) { finish(now,tr("Ошибка чтения карты. Повторим позже.")); return; }
    if ((code!=0 && code!=4) || next_>last || count>quint64(last)-next_+1) return invalid();

    // Validate the entire reply before any write. SQLite advances its cursor with each event.
    QList<QVariantMap> events;
    if (code==4) {
        const QString gap=tr(" Обнаружен пропуск в журнале карты.");
        if (!warning_.contains(gap)) warning_.prepend(gap);
        events.append(QVariantMap{{"kind","gap"}});
    }
    for (int i=0; i<count; ++i) {
        auto event=decodeRecord(d.mid(20+64*i,64),next_+i);
        if (event.isEmpty()) return invalid();
        if (sampleLake_ < 0 || event["lake"].toInt()==sampleLake_)
            event["telemetry"]=telemetry(event["utcMs"].toLongLong());
        events.append(event);
    }
    for (const auto &event : events) {
        if (!journal_.importEvent(cardKey(),next_,event)) {
            finish(now,tr("Не удалось записать событие на телефон."));
            return;
        }
        ++next_;
    }
    if (!next_ || next_>last) finish(now,tr("Все доступные события загружены."));
    else { due_=now+100; setMessage(tr("События с карты: %1 из %2").arg(next_-1).arg(last)+warning_); }
}
