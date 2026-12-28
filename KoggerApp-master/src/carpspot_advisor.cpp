#include "carpspot_advisor.h"
#include "carpspot_model.h"
#include "carpspot_acoustics.h"
#include <algorithm>
#include "carpspot_weather.h"
#include "fishing_journal.h"
#include "fishing_sync.h"

#include <QDateTime>
#include <QDir>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QtConcurrentRun>
#include <QtMath>
#include <cmath>

namespace {
constexpr qint64 hour=3600000;
constexpr int maxFile=32*1024*1024;
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
QString f(double n,int decimals=1) { return QString::number(n,'f',decimals); }
QString when(qint64 ms) { return QDateTime::fromMSecsSinceEpoch(ms).toString("dd.MM.yy HH:mm"); }

QVariantMap defaults() {
    return {{"radiusM",2.},{"noiseM",.10},{"armErrorM",1.5},{"offsetHours",0},
            {"clearAccess",false},{"autoWeather",false},{"waterC",""}};
}

QString numberText(QVariant v) { return v.toString().trimmed().replace(',','.'); }
double checked(const QVariant &v,double low,double high) {
    bool ok=false;
    const auto x=numberText(v).toDouble(&ok);
    if (!ok || !std::isfinite(x) || x<low || x>high)
        throw QStringLiteral("Нужно число от %1 до %2.").arg(low).arg(high);
    return x;
}
QVariantMap validated(const QVariantMap &args) {
    auto o=defaults();
    for (auto it=o.begin();it!=o.end();++it) if (args.contains(it.key())) it.value()=args.value(it.key());
    o["radiusM"]=checked(o["radiusM"],1,50);
    o["noiseM"]=checked(o["noiseM"],0,10);
    o["armErrorM"]=checked(o["armErrorM"],0,100);
    const auto offset=checked(o["offsetHours"],0,24);
    if (std::floor(offset)!=offset) throw QStringLiteral("Укажите целое число часов.");
    o["offsetHours"]=int(offset);
    o["waterC"]=numberText(o["waterC"]);
    if (!o["waterC"].toString().isEmpty()) checked(o["waterC"],0,45);
    for (auto key:{"clearAccess","autoWeather"}) {
        if (o[key].typeId()!=QMetaType::Bool) throw QStringLiteral("Проверьте переключатели условий.");
    }
    return o;
}

// Parse one complete independent layer. Partial measurements are never zero-filled.
void layers(QVariantMap &point,const QVariantMap &a) {
    const auto access=a.value("access","default").toString();
    if (access!="default" && access!="blocked" && access!="clear")
        throw QStringLiteral("Проверьте доступность места.");
    for (auto k:{"probeCm","sinkerCm"}) {
        const auto v=a.value(k);
        if (!numberText(v).isEmpty()) checked(v,0,1000);
    }
    const auto reference=a.value("reference").toString();
    if (!reference.isEmpty() && reference!="soft" && reference!="hard")
        throw QStringLiteral("Неизвестный тип контрольного грунта.");
    if (!reference.isEmpty() && !point.value("echo").toMap().value("referenceOk").toBool())
        throw QStringLiteral("Для эталона нужен ровный чистый участок с устойчивым эхом и известной частотой.");
    auto group=[&](QString type,QStringList keys,QStringList fields,QList<double> limits) {
        QVariantMap result;
        for (int i=0;i<keys.size();++i) {
            const auto v=a.value(keys[i]);
            if (!numberText(v).isEmpty()) result[fields[i]]=checked(v,0,limits[i]);
        }
        if (result.isEmpty()) return;
        if (result.size()!=keys.size()) throw QStringLiteral("Заполните все поля выбранного слоя или очистите их.");
        if (type=="bottom" && result["p10"].toDouble()>result["p90"].toDouble())
            throw QStringLiteral("Нижняя граница твёрдости выше верхней.");
        point[type]=result;
    };
    group("bottom",{"bottomCenter","bottomLow","bottomHigh","bottomQuality"},
          {"center","p10","p90","quality"},{1,1,1,1});
    group("vegetation",{"grassCore","grassRing","grassQuality"},{"core","ring","quality"},{1,1,1});
    if (!reference.isEmpty() && point.value("vegetation").toMap().value("core").toDouble() > .1)
        throw QStringLiteral("Для эталона грунта нужен чистый участок без травы.");
    group("bank",{"bankBearing","bankDistance","fetchM","bankQuality"},
          {"toward_deg","distance_m","fetch_m","quality"},{360,100000,100000,1});
}

QString coordinateKey(const QVariantMap &point) {
    return f(point.value("lat").toDouble(),7)+","+f(point.value("lon").toDouble(),7);
}
double distance(const QVariantMap &a,const QVariantMap &b) {
    const double north=(a.value("lat").toDouble()-b.value("lat").toDouble())*111195.;
    const double east=std::remainder(a.value("lon").toDouble()-b.value("lon").toDouble(),360.)
        *111195.*cos(qDegreesToRadians(a.value("lat").toDouble()));
    return std::hypot(north,east);
}
// A place has immutable coordinates. A manually associated slot can have
// different coordinates and must only be displayed at its actual target.
QVariantList locations(const QVariantList &places,const QVariantList &waypoints,int lake) {
    QHash<int,QVariantMap> records;
    QHash<QString,int> indices;
    QVariantList out;
    for (const auto &v:places) {
        auto m=v.toMap();
        if (m.value("lake").toInt()!=lake) continue;
        m["currentSlot"]=0;
        records.insert(m["id"].toInt(),m);
        indices.insert(coordinateKey(m),out.size());
        out.append(m);
    }
    for (const auto &v:waypoints) {
        const auto w=v.toMap();
        if (w.value("lake").toInt()!=lake) continue;
        auto m=records.value(w["placeId"].toInt());
        if (m.isEmpty()) continue;
        m["currentSlot"]=w["slot"]; m["lat"]=w["lat"]; m["lon"]=w["lon"];
        const auto key=coordinateKey(m);
        if (indices.contains(key)) out[indices.value(key)]=m;
        else { indices.insert(key,out.size()); out.append(m); }
    }
    return out;
}
QVariantList targets(const QVariantList &sites,const QVariantMap &exclusions) {
    QVariantList out;
    for (const auto &v:sites) {
        const auto m=v.toMap();
        const int id=m["id"].toInt();
        const auto tag=QString("M%1@%2").arg(id).arg(coordinateKey(m));
        out.append(QVariantMap{{"id",tag},{"placeId",id},{"name",m["name"]},
                               {"slot",m["currentSlot"]},{"lat",m["lat"]},{"lon",m["lon"]}});
    }
    // Preserve a selectable origin for a previous exclusion even if grid
    // alignment changed since the last survey.
    for (auto it=exclusions.cbegin();it!=exclusions.cend();++it) {
        const auto coords=it.key().split(',');
        if (coords.size()==2) out.append(QVariantMap{{"id","excluded@"+it.key()},
            {"lat",coords.first().toDouble()},{"lon",coords.last().toDouble()}});
    }
    return out;
}
QUrl urlFor(const QVariantMap &s) {
    const auto points=s.value("points").toList();
    if (points.isEmpty()) return {};
    const double ref=points.first().toMap().value("lon").toDouble();
    double latitude=0, longitude=0;
    for (const auto &v:points) {
        const auto p=v.toMap();
        latitude+=p.value("lat").toDouble();
        longitude+=std::remainder(p.value("lon").toDouble()-ref,360.);
    }
    return CarpSpot::weatherUrl(latitude/points.size(),std::remainder(ref+longitude/points.size(),360.));
}

QString reason(const QVariantMap &p) {
    const auto flags=p.value("flags").toList();
    QStringList out;
    if (flags.contains("blocked")) out << QStringLiteral("Участок закрыт");
    if (p.value("blankReview").toBool()) out << QStringLiteral("Рядом 0 поклёвок за ≥8 уд.-ч. Проверьте место отдельно");
    else if (flags.contains("unknown")) out << QStringLiteral("Подтвердите доступность");
    if (flags.contains("rescan")) out << QStringLiteral("Нужен повторный промер или точнее сброс");
    if (flags.contains("check_rig")) out << QStringLiteral("Много травы в центре, проверьте подачу");
    if (flags.contains("near_duplicate")) out << QStringLiteral("Рядом уже выбран более высокий балл");
    return out.join(" · ");
}
QString explanation(const QVariantMap &p) {
    const auto z=p.value("depth_m").toDouble();
    const auto down=p.value("ring_p90_m").toDouble()-z, up=z-p.value("ring_p10_m").toDouble();
    QStringList parts;
    parts << QStringLiteral("Вокруг %1–%2 м, размах в центре %3 м")
        .arg(f(z-up,2),f(z+down,2),f(p.value("span_m").toDouble(),2));
    if (p.value("terms").toMap()["relief"].toDouble()>12)
        parts << (down>up?QStringLiteral("рядом глубже"):QStringLiteral("рядом мельче"));
    if (p.contains("bottom")) parts << QStringLiteral("индекс плотности %1").arg(f(p["bottom"].toMap()["center"].toDouble(),2));
    if (p.contains("vegetation")) parts << QStringLiteral("трава в центре %1%").arg(qRound(100*p["vegetation"].toMap()["core"].toDouble()));
    const auto ground=p.value("bottom").toMap(), grass=p.value("vegetation").toMap();
    if (ground.value("quality").toDouble()>=.4 && ground.value("center").toDouble()>=.65 &&
        ground.value("center").toDouble()-ground.value("p10").toDouble()>=.3)
        parts << QStringLiteral("плотное пятно среди более мягкого грунта");
    if (grass.value("quality").toDouble()>=.45 && grass.value("core").toDouble()<=.15 &&
        grass.value("ring").toDouble()>=.45)
        parts << QStringLiteral("возможное окно в траве");
    if (p.contains("thermal")) parts << QStringLiteral("разница воды %1 °C").arg(f(p["thermal"].toMap()["delta_c"].toDouble()));
    if (p.value("historyHours").toDouble()>0)
        parts << QStringLiteral("история %1 балла").arg(f(p["finalScore"].toDouble()-p["score"].toDouble(),2));
    return parts.join(" · ");
}
}

CarpSpotAdvisor::CarpSpotAdvisor(FishingJournal &journal,FishingSync &sync,const QString &root,
                                 Collector collect,Downloader download)
    : journal_(journal),sync_(sync),root_(root),collector_(std::move(collect)),
      downloader_(download?std::move(download):Downloader(CarpSpot::download)),options_(defaults()) {
    status_=tr("Откройте промер с GPS и глубиной или восстановите последний.");
    journalDelay_.setSingleShot(true);
    journalDelay_.setInterval(500);
    connect(&journal_,&FishingJournal::changed,this,[this] {
        if (hasSurvey() && !busy_) journalDelay_.start();
    });
    connect(&journalDelay_,&QTimer::timeout,this,[this] {
        if (hasSurvey() && !busy_ && (journal_.entries()!=lastEntries_ || journal_.places()!=lastPlaces_ || journal_.waypoints()!=lastWaypoints_)) update();
    });
    connect(&sync_,&FishingSync::lakeChanged,this,[this] {
        if (hasSurvey() && !busy_) update();
    });
    refresh_.setInterval(5*60*1000);
    connect(&refresh_,&QTimer::timeout,this,[this] {
        if (foreground_ && hasSurvey() && !busy_) { update(); maybeWeather(); }
    });
    refresh_.start();
}
void CarpSpotAdvisor::setForeground(bool active) {
    foreground_=active;
    if (active && hasSurvey() && !busy_) { update(); maybeWeather(); }
}
void CarpSpotAdvisor::observeWater(double c,qint64 measuredMs) {
    if (sync_.currentLake()<0 || !std::isfinite(c) || c<0 || c>45 || measuredMs<=0) return;
    liveC_=c;
    liveAt_=measuredMs;
    liveLake_=sync_.currentLake();
}
void CarpSpotAdvisor::fail(const QString &msg) { error_=msg; emit changed(); }
void CarpSpotAdvisor::setMapVisible(bool value) {
    if (mapVisible_!=value) { mapVisible_=value; emit changed(); }
}
void CarpSpotAdvisor::clear() {
    ++generation_;
    busy_=fetching_=false;
    lake_=-1;
    echoLayer_=0; measured_.clear(); echoCells_.clear(); echoStats_.clear();
    selected_.clear(); survey_.clear(); annotations_.clear(); conditions_.clear();
    lastEntries_.clear(); lastPlaces_.clear(); lastWaypoints_.clear(); rows_.clear(); warnings_.clear();
    options_=defaults(); error_.clear(); summary_.clear(); advice_.clear();
    weatherError_.clear(); weatherStatus_.clear(); diskError_.clear();
    url_=QUrl{}; forecast_.clear(); fetched_=lastTry_=manualAt_=0;
    status_=tr("Слой закрыт. Промер можно восстановить.");
    emit changed();
}

void CarpSpotAdvisor::analyze(int lake,const QVariantMap &args) {
    if (busy_) return;
    if (lake<0 || lake>9) return fail(tr("Выберите озеро от 0 до 9."));
    QVariantMap o;
    try { o=validated(args); } catch (const QString &msg) { return fail(msg); }
    QString msg;
    auto samples=collector_(&msg);
    if (samples.isEmpty()) return fail(msg.isEmpty()?tr("Нет промера с координатами и обработанной глубиной."):msg);
    const auto at=nowMs();
    auto old=annotations_;
    QVariantMap saved;
    if (lake_!=lake) {
        QFile file(path(lake));
        if (file.exists()) {
            if (file.size()>maxFile || !file.open(QIODevice::ReadOnly))
                return fail(tr("Не удалось проверить сохранённые запреты для этого озера."));
            saved=QJsonDocument::fromJson(file.readAll()).toVariant().toMap();
            if (saved.value("v").toInt()!=1 || saved.value("lake",-1).toInt()!=lake)
                return fail(tr("Не удалось прочитать сохранённый промер. Существующая запись оставлена без изменений."));
        }
        old=saved.value("notes").toMap();
    }
    QVariantMap excluded;
    for (auto it=old.cbegin();it!=old.cend();++it)
        if (it.value().toMap().value("access")=="blocked") excluded[it.key()]=QVariantMap{{"access","blocked"}};
    const auto pts=targets(locations(journal_.places(),journal_.waypoints(),lake),excluded);
    const auto priorWeather=saved.value("forecast").toString().toUtf8();
    const auto priorAt=saved.value("fetched").toLongLong();
    const auto priorUrl=urlFor(saved.value("survey").toMap());
    const auto token=++generation_;
    busy_=true;
    fetching_=false;
    error_.clear();
    emit changed();
    using Output=QPair<QVariantMap,QString>;
    auto watcher=new QFutureWatcher<Output>(this);
    connect(watcher,&QFutureWatcher<Output>::finished,this,[this,watcher,token,lake,o,at,excluded,priorWeather,priorAt,priorUrl] {
        watcher->deleteLater();
        if (token!=generation_) return;
        busy_=false;
        const auto result=watcher->result();
        if (result.first.isEmpty()) return fail(result.second.isEmpty()?tr("Промер слишком редкий для оценки."):result.second);
        setSurvey(lake,result.first,at,o);
        annotations_=excluded;
        if (priorUrl==url_ && priorAt>0) { forecast_=priorWeather; fetched_=priorAt; }
        save();
        update();
        maybeWeather();
    });
    watcher->setFuture(QtConcurrent::run([samples=std::move(samples),pts,o,at] {
        Output result;
        result.first=CarpSpot::survey(samples,pts,o["radiusM"].toDouble(),o["noiseM"].toDouble(),at,&result.second);
        qint64 latest=0;
        for (const auto &fix:samples)
            if (fix.utcMs>latest && fix.utcMs<=at) latest=fix.utcMs;
        if (!result.first.isEmpty() && latest) result.first["lastFixMs"]=latest;
        return result;
    }));
}

void CarpSpotAdvisor::setSurvey(int lake,const QVariantMap &survey,qint64 scanned,const QVariantMap &o) {
    ++generation_; fetching_=false; busy_=false;
    const auto url=urlFor(survey);
    if (lake_!=lake || url_!=url) { forecast_.clear(); fetched_=lastTry_=0; }
    url_=url; weatherError_.clear(); diskError_.clear();
    lake_=lake; scanned_=scanned; survey_=survey; options_=o;
    selected_.clear(); annotations_.clear(); rows_.clear();
    echoLayer_=0; measured_.clear(); echoCells_.clear(); echoStats_.clear();
    manualAt_=o["waterC"].toString().isEmpty()?0:scanned;
    error_.clear();
}
void CarpSpotAdvisor::recalculate(const QVariantMap &args) {
    if (busy_) return;
    if (!hasSurvey()) return fail(tr("Сначала нужен промер."));
    QVariantMap o;
    try { o=validated(args); } catch (const QString &msg) { return fail(msg); }
    if (o["radiusM"]!=options_["radiusM"] || o["noiseM"]!=options_["noiseM"])
        return fail(tr("Для изменения радиуса или шума заново обработайте промер."));
    if (o["waterC"]!=options_["waterC"]) manualAt_=o["waterC"].toString().isEmpty()?0:nowMs();
    options_=o;
    error_.clear();
    save(); update(); maybeWeather();
}

void CarpSpotAdvisor::annotate(const QString &id,const QVariantMap &changes) {
    if (busy_ || !hasSurvey()) return;
    QVariantMap p;
    for (const auto &v:rows_) if (v.toMap()["id"].toString()==id) { p=v.toMap(); break; }
    if (p.isEmpty()) return fail(tr("Участок изменился. Откройте его заново."));
    try { layers(p,changes); } catch (const QString &msg) { return fail(msg); }
    annotations_[coordinateKey(p)]=changes;
    error_.clear();
    save(); update();
}

QString CarpSpotAdvisor::path(int lake) const {
    return QDir(root_).filePath(QString("carpspot-%1.json").arg(lake));
}
void CarpSpotAdvisor::save() {
    diskError_.clear();
    if (!hasSurvey()) return;
    QVariantMap state{{"v",1},{"lake",lake_},{"survey",survey_},{"scanned",scanned_},
                      {"options",options_},{"notes",annotations_},{"fetched",fetched_},
                      {"forecast",QString::fromUtf8(forecast_)}};
    const auto bytes=QJsonDocument::fromVariant(state).toJson(QJsonDocument::Compact);
    QSaveFile file(path(lake_));
    if (bytes.size()>maxFile || !QDir().mkpath(root_) || !file.open(QIODevice::WriteOnly) ||
        file.write(bytes)!=bytes.size() || !file.commit())
        diskError_=tr("Не удалось сохранить промер для работы офлайн.");
}
void CarpSpotAdvisor::restore(int lake) {
    if (busy_) return;
    if (lake<0 || lake>9) return fail(tr("Проверьте номер озера."));
    QFile file(path(lake));
    if (!file.open(QIODevice::ReadOnly)) return fail(tr("На этом озере ещё нет сохранённого промера."));
    if (file.size()>maxFile) return fail(tr("Файл промера слишком большой."));
    auto state=QJsonDocument::fromJson(file.readAll()).toVariant().toMap();
    auto s=state["survey"].toMap();
    if (state["v"].toInt()!=1 || state["lake"].toInt()!=lake || state["scanned"].toLongLong()<=0 ||
        state["scanned"].toLongLong()>nowMs() || s["points"].toList().isEmpty())
        return fail(tr("Проверьте часы телефона и сохранённый промер."));
    QVariantMap o;
    try { o=validated(state["options"].toMap()); } catch (const QString &msg) { return fail(msg); }
    // A previous permission to fish or send data does not silently carry over.
    o["clearAccess"]=false; o["autoWeather"]=false; o["offsetHours"]=0; o["waterC"]="";
    setSurvey(lake,s,state["scanned"].toLongLong(),o);
    annotations_=state["notes"].toMap();
    for (auto it=annotations_.begin();it!=annotations_.end();++it) {
        auto a=it.value().toMap();
        if (a.value("access")=="clear") a["access"]="default";
        it.value()=a;
    }
    forecast_=state["forecast"].toString().toUtf8();
    fetched_=state["fetched"].toLongLong();
    update();
}

void CarpSpotAdvisor::maybeWeather() {
    if (!foreground_ || !options_.value("autoWeather").toBool() || !hasSurvey() || fetching_ || busy_) return;
    const auto now=nowMs();
    if ((!lastTry_ || now-lastTry_>=15*60*1000) && (!fetched_ || now-fetched_>=hour || now<fetched_))
        fetchWeather();
}
void CarpSpotAdvisor::fetchWeather() {
    if (fetching_ || busy_) return;
    if (!hasSurvey() || url_.isEmpty()) return fail(tr("Для запроса погоды сначала обработайте промер."));
    const auto token=generation_;
    fetching_=true; lastTry_=nowMs(); error_.clear(); weatherError_.clear();
    emit changed();
    auto watcher=new QFutureWatcher<QByteArray>(this);
    connect(watcher,&QFutureWatcher<QByteArray>::finished,this,[this,watcher,token] {
        watcher->deleteLater();
        if (token!=generation_) return;
        fetching_=false;
        const auto json=watcher->result();
        const auto now=nowMs();
        if (CarpSpot::forecast(json,now,now,now).isEmpty()) {
            weatherError_=tr("Нет свежего ответа от Open-Meteo. ");
        } else {
            forecast_=json; fetched_=now; weatherError_.clear();
            save();
        }
        update();
    });
    watcher->setFuture(QtConcurrent::run([fn=downloader_,url=url_] { return fn(url); }));
}

namespace {
struct Evaluation {
    QVariantList rows;
    QString error;
    QStringList warnings;
    QVariantList measured;
    QVariantMap stats;
    int orderCount=0;
};

// Use confirmed rod-hours for the warning. No catch or elapsed time is copied
// onto adjacent cells. Suppress automatic selection over the old footprint.
Evaluation evaluate(QVariantMap survey,QVariantMap notes,QVariantMap options,
                    QVariantList places,QVariantList entries,int lake,qint64 forecastAt,double age) {
    Evaluation out;
    const auto radius=survey["radius_m"].toDouble();
    QHash<QString,QVariantMap> byCoord;
    QVariantList blank, forbidden;
    for (const auto &v:places) {
        const auto m=v.toMap();
        if (m.value("lake").toInt()!=lake) continue;
        byCoord[coordinateKey(m)]=m;
        if (m["confirmedHours"].toDouble()>=8 && !m["bites"].toInt()) blank.append(m);
    }
    const auto raw=survey["points"].toList();
    for (auto it=notes.cbegin();it!=notes.cend();++it) {
        if (it.value().toMap().value("access")!="blocked") continue;
        const auto pos=it.key().split(',');
        if (pos.size()==2) forbidden.append(QVariantMap{{"lat",pos.first().toDouble()},{"lon",pos.last().toDouble()}});
    }
    QVariantList points;
    // The survey (including the original echo estimates) is immutable.
    // Rebuild local calibration on every edit, including removal of a label.
    CarpSpot::EchoCalibration calibration;
    for (const auto &v:raw) {
        const auto p=v.toMap();
        const auto ref=notes.value(coordinateKey(p)).toMap().value("reference").toString();
        if (!ref.isEmpty()) calibration.add(p.value("echo").toMap(),ref);
    }
    out.stats=survey.value("echoStats").toMap();
    out.stats["soft"]=calibration.softCount();
    out.stats["hard"]=calibration.hardCount();
    int calibrated=0;
    const auto measured=survey.value("measured").toList();
    out.measured.reserve(measured.size());
    for (const auto &v:measured) {
        auto m=v.toMap();
        const auto h=calibration.hardness(m);
        if (std::isfinite(h)) {
            m["softness"]=1.-h;
            ++calibrated;
        }
        out.measured.append(m);
    }
    out.stats["calibrated"]=calibrated;
    out.stats["cells"]=measured.size();
    bool review=false;
    for (const auto &v:raw) {
        auto p=v.toMap();
        const auto key=coordinateKey(p);
        const auto place=byCoord.value(key);
        const auto a=notes.value(key).toMap();
        p["annotations"]=a;
        p["placeId"]=place.value("id",0);
        p["slot"]=place.value("currentSlot",0);
        p["name"]=place.value("name",QStringLiteral("Участок %1").arg(points.size()+1));
        calibration.apply(p);
        // Manual groups override automatic estimates independently.
        try { layers(p,a); } catch (const QString &msg) { out.error=msg; return out; }
        const auto access=a.value("access","default").toString();
        bool check=false,blocked=access=="blocked";
        if (!blocked) for (const auto &b:forbidden)
            if (distance(p,b.toMap())<=radius) { blocked=true; break; }
        if (!blocked && access!="clear") for (const auto &b:blank)
            if (distance(p,b.toMap())<=radius) { review=check=true; break; }
        p["blankReview"]=check;
        p["access"]=blocked?"blocked":(!check && (access=="clear" || options["clearAccess"].toBool()))?"clear":"unknown";
        p["error_m"]=qMax(p["error_m"].toDouble(),options["armErrorM"].toDouble());
        if (p.contains("thermal")) {
            auto t=p["thermal"].toMap();
            t["age_h"]=t["age_h"].toDouble()+age;
            if (t["age_h"].toDouble()>=3) p.remove("thermal"); else p["thermal"]=t;
        }
        points.append(p);
    }
    survey["points"]=points;
    auto ranked=CarpSpot::rank(survey,entries,lake,forecastAt,&out.error);
    if (!out.error.isEmpty()) return out;
    const auto order=ranked["order"].toList();
    out.orderCount=order.size();
    if (review) out.warnings << QStringLiteral("Участки без поклёвок за 8 уд.-ч и более требуют отдельной проверки.");
    if (order.isEmpty()) out.warnings << QStringLiteral("Нет допущенных мест. Откройте участок и проверьте доступ и качество промера.");
    if (!ranked["overlap"].toList().isEmpty())
        out.warnings << QStringLiteral("Диапазоны перекрываются. При уточнении данных лидер может смениться.");
    if (!ranked["weight_sensitive"].toList().isEmpty())
        out.warnings << QStringLiteral("Лидер зависит от выбранных весов модели.");
    const auto ordered=ranked["rows"].toList();
    const auto leaders=order.mid(0,3);
    QVariantList best,named,more;
    bool hasGround=false,hasGrass=false;
    // Keep sorted leaders and always surface known places before the remaining grid.
    for (const auto &v:ordered) {
        auto p=v.toMap();
        const auto pos=leaders.indexOf(p["id"]);
        p["rank"]=int(pos+1);
        auto &bucket=pos>=0?best:(p["placeId"].toInt() || !p["annotations"].toMap().isEmpty())?named:more;
        if (bucket.size()>=80) continue;
        hasGround|=p.contains("bottom");
        hasGrass|=p.contains("vegetation");
        p["explanation"]=explanation(p);
        p["reason"]=reason(p);
        bucket.append(p);
    }
    if (!hasGround || !hasGrass) out.warnings << QStringLiteral("Неизмеренные свойства грунта и травы не добавляют баллов.");
    out.rows=(best+named+more).mid(0,80);
    return out;
}

QString transferAdvice(FishingJournal &j,int lake,const QVariantList &rows,double radius) {
    const auto trip=j.session();
    if (trip.isEmpty() || trip["lake"].toInt()!=lake) return {};
    QVariantMap slow, productive;
    int most=1;
    double longest=0, depth=0;
    const auto rods=j.rods();
    const auto now=nowMs();
    QHash<int,double> openHours;
    for (const auto &v:rods) {
        const auto rod=v.toMap();
        if (rod["entryId"].toInt())
            openHours[rod["placeId"].toInt()]+=qMax(0.,(now-rod["startedMs"].toLongLong())/double(hour));
    }
    for (const auto &v:rods) {
        const auto rod=v.toMap();
        if (!rod["entryId"].toInt()) continue;
        const int place=rod["placeId"].toInt();
        const auto stats=j.statistics(trip["id"].toInt(),place);
        const int bites=stats["bites"].toInt();
        // Open intervals inform the reminder only. Unresolved closed entries never count as blanks.
        const double elapsed=stats["confirmedHours"].toDouble()+openHours.value(place);
        if (bites>most) for (const auto &row:rows) {
            const auto m=row.toMap();
            if (m["placeId"].toInt()!=place || coordinateKey(m)!=coordinateKey(rod)) continue;
            most=bites;
            productive=rod;
            depth=m["depth_m"].toDouble();
            break;
        }
        if (!bites && elapsed>=8 && elapsed>longest) { longest=elapsed; slow=rod; }
    }
    if (slow.isEmpty() || productive.isEmpty()) return {};
    for (const auto &v:rows) {
        const auto m=v.toMap();
        if (!m["rank"].toInt() || distance(m,productive)>50 ||
            std::abs(m["depth_m"].toDouble()-depth)>.6) continue;
        bool overlaps=false;
        for (const auto &i:rods) {
            const auto r=i.toMap();
            if (r["entryId"].toInt() && distance(m,r)<2*radius) { overlaps=true; break; }
        }
        if (overlaps) continue;
        return QStringLiteral("На месте удилища №%1 суммарно %2 уд.-ч без отмеченных поклёвок. Если поклёвок не было, рассмотрите вариант %3 рядом с удилищем №%4. Глубины схожи. Проверьте лески и путь вываживания.")
                .arg(slow["rod"].toInt()).arg(f(longest)).arg(m["rank"].toInt()).arg(productive["rod"].toInt());
    }
    return {};
}
}

void CarpSpotAdvisor::update() {
    if (!hasSurvey() || busy_) return;
    const auto now=nowMs();
    if (now<scanned_) { rows_.clear(); return fail(tr("Проверьте системные часы.")); }
    auto s=survey_;
    const qint64 at=now+options_["offsetHours"].toInt()*hour;
    const double age=(at-scanned_)/double(hour);
    const auto center=s["points"].toList().first().toMap();
    s["solar_deg"]=CarpSpot::solarAltitude(center["lat"].toDouble(),center["lon"].toDouble(),at);
    s["day"]=QDateTime::fromMSecsSinceEpoch(at).date().dayOfYear();
    QVariantMap water=s.take("water").toMap();
    if (!water.isEmpty()) water["age_h"]=water["age_h"].toDouble()+age;
    QString source=tr("промер");
    if (manualAt_>0 && manualAt_<=now && at-manualAt_<6*hour && !options_["waterC"].toString().isEmpty()) {
        water={{"quality",.8},{"c",options_["waterC"].toDouble()},{"age_h",(at-manualAt_)/double(hour)}};
        source=tr("вручную");
    } else if (liveAt_>0 && liveAt_<=now && liveLake_==lake_ && sync_.currentLake()==lake_ &&
               (water.isEmpty() || water["age_h"].toDouble()>(at-liveAt_)/double(hour)+.25)) {
        water={{"quality",.5},{"c",liveC_},{"age_h",(at-liveAt_)/double(hour)}};
        source=tr("датчик, один замер");
    }
    const auto weather=CarpSpot::forecast(forecast_,fetched_,now,at);
    const auto wind=weather.value("wind").toMap();
    if (!weather.isEmpty()) s["weather"]=weather;
    if (!water.isEmpty() && water["age_h"].toDouble()<6) s["water"]=water;
    const bool wet=s.contains("water");
    conditions_={{"atMs",at},{"calculatedMs",now},{"scannedMs",scanned_},{"day",s["day"]},
                 {"solarDeg",s["solar_deg"]},{"lake",lake_},{"offsetHours",options_["offsetHours"]}};
    if (wet) {
        conditions_["waterC"]=water["c"];
        conditions_["waterAgeH"]=water["age_h"];
        conditions_["waterSource"]=source;
    }
    summary_=tr("%1 · Солнце %2°").arg(when(at),f(s["solar_deg"].toDouble(),0));
    if (wet) summary_+=tr(" · Вода %1 °C (%2, %3 ч)").arg(f(water["c"].toDouble()),source,f(water["age_h"].toDouble()));
    else summary_+=water.isEmpty()?tr(" · Нет температуры воды"):tr(" · Температура старше 6 ч");
    weatherStatus_=weatherError_;
    if (weather.isEmpty()) {
        weatherStatus_+=fetched_?tr("Кэш устарел или нет выбранного часа. Баллы без прогноза."):tr("Расчёт без прогноза.");
    } else {
        conditions_["weatherAgeH"]=weather["age_h"];
        for (auto k:{"cloud","airC","pressureHpa","rainMm"}) if (weather.contains(k)) conditions_[k]=weather[k];
        weatherStatus_+=tr("Open-Meteo · загружено %1 ч назад").arg(f(weather["age_h"].toDouble()));
        if (weather.contains("airC")) weatherStatus_+=tr(" · воздух %1 °C").arg(f(weather["airC"].toDouble()));
        if (weather.contains("cloud")) weatherStatus_+=tr(" · облачность %1%").arg(qRound(100*weather["cloud"].toDouble()));
        if (!wind.isEmpty()) {
            conditions_["windMs"]=wind["speed_ms"]; conditions_["windFrom"]=wind["from_deg"];
            weatherStatus_+=tr(" · ветер %1 м/с с %2°").arg(f(wind["speed_ms"].toDouble()),f(wind["from_deg"].toDouble(),0));
        }
        if (weather.contains("pressureHpa")) weatherStatus_+=tr(" · %1 гПа").arg(f(weather["pressureHpa"].toDouble(),0));
        if (weather.contains("rainMm")) weatherStatus_+=tr(" · %1 мм").arg(f(weather["rainMm"].toDouble()));
    }
    lastEntries_=journal_.entries();
    lastPlaces_=journal_.places();
    lastWaypoints_=journal_.waypoints();
    const auto token=generation_;
    busy_=true;
    emit changed();
    auto watcher=new QFutureWatcher<Evaluation>(this);
    connect(watcher,&QFutureWatcher<Evaluation>::finished,this,[this,watcher,token,wet,age] {
        watcher->deleteLater();
        if (token!=generation_) return;
        busy_=false;
        auto r=watcher->result();
        rows_=r.rows;
        measured_=r.measured;
        echoStats_=r.stats;
        refreshEchoCells();
        if (!r.error.isEmpty()) { status_.clear(); return fail(r.error); }
        warnings_=r.warnings;
        if (!diskError_.isEmpty()) warnings_.prepend(diskError_);
        if (!wet) warnings_ << tr("Без свежей воды температурная и ветровая поправки отключены.");
        const qint64 fix=survey_.value("lastFixMs").toLongLong();
        if (!fix) warnings_ << tr("Дата съёмки неизвестна. Указано время обработки.");
        if ((fix && nowMs()-fix>24*hour) || age-options_["offsetHours"].toInt()>24)
            warnings_ << tr("Промеру больше суток. Проверьте глубину и растительность.");
        if (sync_.currentLake()>=0 && sync_.currentLake()!=lake_) warnings_.prepend(tr("На кораблике выбрано другое озеро."));
        status_=tr("Озеро %1 · %2 · проверено %3, допущено %4")
            .arg(lake_).arg(fix?tr("последний GPS %1").arg(when(fix)):tr("обработано %1").arg(when(scanned_))).arg(survey_["points"].toList().size()).arg(r.orderCount);
        advice_=transferAdvice(journal_,lake_,rows_,options_["radiusM"].toDouble());
        emit changed();
        if (journal_.entries()!=lastEntries_ || journal_.places()!=lastPlaces_ || journal_.waypoints()!=lastWaypoints_) journalDelay_.start();
        maybeWeather();
    });
    const auto sites=locations(lastPlaces_,lastWaypoints_,lake_);
    watcher->setFuture(QtConcurrent::run(evaluate,s,annotations_,options_,sites,lastEntries_,lake_,at,age));
}

void CarpSpotAdvisor::setEchoLayer(int layer) {
    if (layer<0 || layer>5 || (layer && !hasSurvey())) return;
    if (layer) mapVisible_=true;
    echoLayer_=layer;
    refreshEchoCells();
    emit changed();
}

void CarpSpotAdvisor::refreshEchoCells() {
    echoCells_.clear();
    if (!echoLayer_ || measured_.isEmpty()) return;
    const auto low=survey_.value("depth_p10_m").toDouble();
    const auto high=survey_.value("depth_p90_m").toDouble();
    const QString key=QStringList{"","depth","first","tail","cover","softness"}.at(echoLayer_);
    echoCells_.reserve(measured_.size());
    for (const auto &v:std::as_const(measured_)) {
        const auto p=v.toMap();
        bool ok=false;
        double value=p.value(key).toDouble(&ok);
        if (!ok || !std::isfinite(value)) continue;
        if (echoLayer_==1) value=high>low?(value-low)/(high-low):.5;
        else if (echoLayer_==2) value/=255.;
        echoCells_.append(QVariantMap{{"lat",p.value("lat")},{"lon",p.value("lon")},
                                      {"value",std::clamp(value,0.,1.)}});
    }
}

QVariantList CarpSpotAdvisor::echoCells() const {
    if (!mapVisible_ || !hasSurvey() || (sync_.currentLake()>=0 && sync_.currentLake()!=lake_)) return {};
    return echoCells_;
}

void CarpSpotAdvisor::showEchoMap() {
    const auto cells=echoCells();
    if (cells.isEmpty()) return;
    const double lon0=survey_.value("origin_lon").toDouble();
    double north=-90,south=90,west=180,east=-180;
    for (const auto &v:cells) {
        const auto p=v.toMap();
        const double lat=p.value("lat").toDouble();
        const double lon=std::remainder(p.value("lon").toDouble()-lon0,360.);
        north=qMax(north,lat); south=qMin(south,lat);
        east=qMax(east,lon); west=qMin(west,lon);
    }
    const auto lat=(north+south)/2;
    const double size=111195.*std::max(north-south,(east-west)*cos(qDegreesToRadians(lat)));
    emit focusRequested(lat,std::remainder(lon0+(east+west)/2,360.),qMax(3.,.4*size));
}

QVariantList CarpSpotAdvisor::markers() const {
    QVariantList result;
    if (!mapVisible_ || !hasSurvey() || (sync_.currentLake()>=0 && sync_.currentLake()!=lake_)) return result;
    for (auto v:rows_) {
        auto p=v.toMap();
        const bool selected=p["id"].toString()==selected_;
        if (!selected && !p["rank"].toInt()) continue;
        p["selected"]=selected;
        p["radius"]=options_["radiusM"];
        result.append(p);
    }
    return result;
}

void CarpSpotAdvisor::focus(const QString &id) {
    for (const auto &v:rows_) {
        const auto p=v.toMap();
        if (p["id"].toString()!=id) continue;
        selected_=id;
        mapVisible_=true;
        emit changed();
        emit focusRequested(p["lat"].toDouble(),p["lon"].toDouble(),options_["radiusM"].toDouble());
        return;
    }
}
QVariantMap CarpSpotAdvisor::snapshot(const QString &id) const {
    if (busy_ || fetching_ || !hasSurvey() || !error_.isEmpty() || journal_.entries()!=lastEntries_ ||
        journal_.places()!=lastPlaces_ || journal_.waypoints()!=lastWaypoints_ || (sync_.currentLake()>=0 && sync_.currentLake()!=lake_)) return {};
    for (const auto &v:rows_) {
        const auto m=v.toMap();
        if (m["id"].toString()==id && m["rank"].toInt()>0) {
            return {{"version","0.1+history-0.1"},{"point",m},{"conditions",conditions_},
                    {"radiusM",options_["radiusM"]},{"noiseM",options_["noiseM"]}};
        }
    }
    return {};
}
