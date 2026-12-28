#include "carpspot_advisor.h"
#include "carpspot_weather.h"
#include "fishing_journal.h"
#include "fishing_sync.h"
#include <QtTest>
#include <QUrlQuery>
#include <atomic>

namespace {
constexpr qint64 hour=3600000;
QByteArray forecastAt(qint64 timestamp) {
    QJsonObject units{{"time","unixtime"},{"temperature_2m","°C"},{"cloud_cover","%"},
                      {"wind_speed_10m","m/s"},{"wind_direction_10m","°"},
                      {"pressure_msl","hPa"},{"precipitation","mm"}};
    QJsonArray times,cloud,wind,dir,temp,pressure,rain;
    for (int i=-3;i<=25;++i) {
        times.append((timestamp/hour+i)*3600);
        cloud.append(38); wind.append(4); dir.append(i==-1?350:5);
        temp.append(19); pressure.append(1011); rain.append(0);
    }
    const QJsonObject data{{"time",times},{"temperature_2m",temp},{"cloud_cover",cloud},
        {"wind_speed_10m",wind},{"wind_direction_10m",dir},{"pressure_msl",pressure},{"precipitation",rain}};
    return QJsonDocument(QJsonObject{{"hourly_units",units},{"hourly",data}}).toJson();
}
QVector<CarpSpot::Sample> track(QString *) {
    QVector<CarpSpot::Sample> s;
    for (int y=-12;y<=12;++y)
        for (int x=-12;x<=12;++x)
            s.append({50.1234567+y/111230.,30.1234567+x/71500., x<3 ? 2. : 3.2});
    return s;
}
QVariantMap findPlace(const CarpSpotAdvisor &a,int id) {
    for (const auto &v:a.rows()) if (v.toMap()["placeId"].toInt()==id) return v.toMap();
    return {};
}
}

class CarpSpotAdvisorTest : public QObject {
    Q_OBJECT
private slots:
    void weatherAndSun() {
        const auto noon=QDateTime::fromString("2026-03-20T12:00:00Z",Qt::ISODate).toMSecsSinceEpoch();
        QVERIFY(CarpSpot::solarAltitude(0,0,noon)>85);
        QVERIFY(CarpSpot::solarAltitude(0,0,noon-12*hour)<-85);
        QVERIFY(CarpSpot::solarAltitude(50,30,noon-2*hour)>38);
        const auto data=forecastAt(noon);
        auto w=CarpSpot::forecast(data,noon-hour,noon,noon);
        QCOMPARE(w["cloud"].toDouble(),.38);
        QCOMPARE(w["age_h"].toDouble(),1.);
        const auto wind=w["wind"].toMap();
        const auto from=wind["from_deg"].toDouble();
        QVERIFY(from<1 || from>359); // vector average across north
        QVERIFY(wind["persistence"].toDouble()>.95);
        QVERIFY(CarpSpot::forecast(data,noon-6*hour,noon,noon).isEmpty());
        QVERIFY(CarpSpot::forecast(data,noon+1,noon,noon).isEmpty());
        QVERIFY(CarpSpot::forecast("{}",noon,noon,noon).isEmpty());
        QVERIFY(CarpSpot::forecast(data,noon,noon,noon+24*hour)["quality"].toDouble()<w["quality"].toDouble());
        const auto url=CarpSpot::weatherUrl(50.1234567,30.1234567);
        QCOMPARE(url.scheme(),"https");
        QCOMPARE(QUrlQuery(url).queryItemValue("latitude"),"50.12");
        QVERIFY(!url.toString().contains("1234567"));
    }
    void historyTransferAndRestore() {
        QTemporaryDir tmp;
        FishingJournal journal(tmp.filePath("test.db"));
        FishingSync sync(journal);
        const auto now=QDateTime::currentMSecsSinceEpoch();
        const auto mark=[](double lat) {
            return QVariantMap{{"number",1},{"latitude",lat},{"longitude",30.1234567}};
        };
        sync.observe(3,{mark(50.1234567)});
        QVERIFY(journal.startSession(3,"Test",3,now-14*hour));
        QVERIFY(journal.deploy({{"slot",1},{"rod",1},{"lat",50.1234567},{"lon",30.1234567},{"timeMs",now-13*hour}}));
        sync.observe(3,{mark(50.1235107)});
        QVERIFY(journal.result(1,{{"outcome","blank"},{"timeMs",now-5*hour}}));
        QVERIFY(journal.deploy({{"slot",1},{"rod",1},{"lat",50.1235107},{"lon",30.1234567},{"timeMs",now-4*hour}}));
        QVERIFY(journal.result(2,{{"outcome","carp"},{"timeMs",now-2*hour},{"weightKg",7.35}}));
        std::atomic_int calls{0};
        const auto download=[&calls,now](const QUrl &) { ++calls; return forecastAt(now); };
        CarpSpotAdvisor a(journal,sync,tmp.path(),track,download);
        auto o=a.options();
        a.analyze(3,o);
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        QVERIFY(a.hasSurvey());
        QVERIFY(a.markers().isEmpty());
        QCOMPARE(calls.load(),0);
        o["clearAccess"]=true;
        o["waterC"]="16,4";
        a.recalculate(o);
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        QVERIFY(!a.markers().isEmpty() && a.markers().size()<=3);
        auto old=findPlace(a,1);
        auto active=findPlace(a,2);
        QCOMPARE(old["slot"].toInt(),0);
        QCOMPARE(old["historyHours"].toDouble(),8.);
        QCOMPARE(old["historyBites"].toInt(),0);
        QVERIFY(old["blankReview"].toBool());
        QCOMPARE(old["rank"].toInt(),0);
        QCOMPARE(active["slot"].toInt(),1);
        QCOMPARE(active["historyHours"].toDouble(),2.);
        QCOMPARE(active["historyCarp"].toInt(),1);
        QVERIFY(active["score"].toDouble()<active["finalScore"].toDouble());
        QVERIFY(old["score"].toDouble()>old["finalScore"].toDouble());
        QCOMPARE(a.conditions()["waterC"].toDouble(),16.4);
        const auto top=a.rows().first().toMap();
        const auto id=top["id"].toString();
        QVERIFY(!a.snapshot(id).isEmpty());
        QVERIFY(a.snapshot(old["id"].toString()).isEmpty());
        QSignalSpy focus(&a,&CarpSpotAdvisor::focusRequested);
        a.focus(id);
        QCOMPARE(focus.size(),1);
        a.annotate(id,{{"grassCore","0.8"}});
        QVERIFY(!a.error().isEmpty());
        a.annotate(id,{{"grassCore","0.8"},{"grassRing","0.3"},{"grassQuality","0.9"}});
        QTRY_VERIFY(!a.busy());
        QVERIFY(a.snapshot(id).isEmpty());
        a.fetchWeather();
        QTRY_VERIFY(!a.weatherBusy() && !a.busy());
        QCOMPARE(calls.load(),1);
        QCOMPARE(a.conditions()["windMs"].toDouble(),4.);
        a.clear();
        QVERIFY(!a.hasSurvey());
        CarpSpotAdvisor resumed(journal,sync,tmp.path(),track,download);
        resumed.restore(3);
        QTRY_VERIFY(!resumed.busy());
        QVERIFY2(resumed.error().isEmpty(),qPrintable(resumed.error()));
        QVERIFY(!resumed.rows().isEmpty());
        QVERIFY(resumed.markers().isEmpty());
        QCOMPARE(resumed.conditions()["windMs"].toDouble(),4.);
        QVERIFY(!resumed.conditions().contains("waterC"));
        QCOMPARE(calls.load(),1);
        o["offsetHours"]=7;
        resumed.recalculate(o);
        QTRY_VERIFY(!resumed.busy());
        QVERIFY(!resumed.conditions().contains("waterC"));
        sync.observe(4,{});
        QTRY_VERIFY(!resumed.busy());
        QVERIFY(resumed.markers().isEmpty());
        resumed.restore(4);
        QVERIFY(!resumed.error().isEmpty());
        QCOMPARE(resumed.lake(),3);
    }
    void reassignedSlotAndPersistentExclusion() {
        QTemporaryDir tmp;
        FishingJournal j(tmp.filePath("test.db"));
        FishingSync sync(j);
        const auto now=QDateTime::currentMSecsSinceEpoch();
        QVERIFY(j.startSession(1,"Test",3,now-12*hour));
        sync.observe(1,{QVariantMap{{"number",1},{"latitude",50.1234567},{"longitude",30.1234567}}});
        sync.observe(1,{QVariantMap{{"number",1},{"latitude",50.1235107},{"longitude",30.1234567}}});
        QVERIFY(j.deploy({{"placeId",1},{"rod",1},{"slot",1},{"lat",50.1235107},{"lon",30.1234567},{"timeMs",now-3*hour}}));
        QVERIFY(j.result(1,{{"outcome","carp"},{"timeMs",now-hour}}));
        CarpSpotAdvisor a(j,sync,tmp.path(),track,[](const QUrl &){return QByteArray();});
        auto o=a.options();
        o["clearAccess"]=true;
        a.analyze(1,o);
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        auto at=[&a](double lat) {
            for (const auto &v:a.rows()) {
                const auto row=v.toMap();
                if (qAbs(row["lat"].toDouble()-lat)<1e-8 && qAbs(row["lon"].toDouble()-30.1234567)<1e-8)
                    return row;
            }
            return QVariantMap{};
        };
        auto original=at(50.1234567), current=at(50.1235107);
        QCOMPARE(original["placeId"].toInt(),1);
        QCOMPARE(original["slot"].toInt(),0);
        QCOMPARE(current["placeId"].toInt(),1);
        QCOMPARE(current["slot"].toInt(),1);
        QCOMPARE(current["historyCarp"].toInt(),1);
        a.annotate(current["id"].toString(),{{"access","blocked"}});
        QTRY_VERIFY(!a.busy());
        a.clear();
        // Reprocessing directly (without "restore") must respect previous exclusions.
        a.analyze(1,o);
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        current=at(50.1235107);
        QCOMPARE(current["annotations"].toMap()["access"].toString(),QString("blocked"));
        QCOMPARE(current["rank"].toInt(),0);
        QVERIFY(!a.markers().isEmpty());
    }
    void moveSuggestionUsesOnlyOpenAndConfirmedEffort() {
        QTemporaryDir tmp;
        FishingJournal j(tmp.filePath("test.db"));
        FishingSync sync(j);
        const auto now=QDateTime::currentMSecsSinceEpoch();
        QVERIFY(j.startSession(1,"Test",3,now-12*hour));
        auto deploy=[&](int rod,int ago) {
            return j.deploy({{"rod",rod},{"slot",rod==2?2:1},{"lat",rod==2?50.1235107:50.1234027},
                             {"lon",30.1233700},{"timeMs",now-ago*hour}});
        };
        QVERIFY(deploy(1,11));
        QVERIFY(deploy(1,5)); // previous interval unresolved
        QVERIFY(deploy(2,10));
        QVERIFY(j.result(3,{{"outcome","carp"},{"timeMs",now-8*hour}}));
        QVERIFY(deploy(2,7));
        QVERIFY(j.result(4,{{"outcome","carp"},{"timeMs",now-4*hour}}));
        QVERIFY(deploy(2,3));
        auto shallow=[](QString *err) {
            auto s=track(err);
            for (auto &p:s) if (p.depthM>3) p.depthM=2.45;
            return s;
        };
        CarpSpotAdvisor a(j,sync,tmp.path(),shallow,[](const QUrl &){return QByteArray();});
        auto o=a.options();
        o["clearAccess"]=true;
        a.analyze(1,o);
        QTRY_VERIFY(!a.busy());
        QVERIFY(!a.markers().isEmpty());
        QVERIFY(a.advice().isEmpty());
        QVERIFY(deploy(3,4)); // two active rods on the same spot, 5+4 rod-hours
        QTRY_VERIFY(!a.advice().isEmpty());
        QVERIFY(a.advice().contains("№1"));
        QVERIFY(a.advice().contains("№2"));
        QCOMPARE(findPlace(a,1)["historyHours"].toDouble(),0.);
        QVERIFY(!findPlace(a,1)["blankReview"].toBool());
    }
    void invalidAndOffline() {
        QTemporaryDir tmp;
        FishingJournal j(":memory:");
        FishingSync sync(j);
        std::atomic_int calls{0};
        CarpSpotAdvisor a(j,sync,tmp.path(),track,[&](const QUrl &){ ++calls; return QByteArray(); });
        auto o=a.options();
        o["waterC"]="nan";
        a.analyze(0,o);
        QVERIFY(!a.error().isEmpty());
        QVERIFY(!a.hasSurvey());
        o=a.options();
        o["clearAccess"]=true;
        o["autoWeather"]=true;
        o["armErrorM"]=3.;
        a.analyze(0,o);
        QTRY_VERIFY(!a.busy() && !a.weatherBusy() && calls.load()==1);
        QVERIFY(a.hasSurvey() && a.markers().isEmpty());
        QVERIFY(!a.rows().isEmpty());
        QVERIFY(a.weatherStatus().contains("Open-Meteo"));
        o["armErrorM"]=1.;
        a.recalculate(o);
        QTRY_VERIFY(!a.busy());
        QVERIFY(!a.markers().isEmpty());
        QCOMPARE(calls.load(),1);
        a.analyze(0,o);
        a.clear();
        QTest::qWait(150);
        QVERIFY(!a.hasSurvey());
    }
};
QTEST_GUILESS_MAIN(CarpSpotAdvisorTest)
#include "carpspot_advisor_test.moc"
