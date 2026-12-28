#include "carpspot_model.h"

#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QtTest>
#include <limits>

namespace {
constexpr qint64 hour = 3600000;
constexpr qint64 now = 1798452000000;

QVariantMap patch(const QString &id = "A", int placeId = 7, double x = 0)
{
    return {{"id",id}, {"placeId",placeId}, {"x_m",x}, {"y_m",0}, {"lat",50.}, {"lon",30.},
            {"name","Прибрежная бровка"}, {"slot",3}, {"tag","keep"}, {"access","clear"},
            {"coverage",1.}, {"depth_q",1.}, {"error_m",1.}, {"depth_m",2.}, {"span_m",.1},
            {"ring_p10_m",1.8}, {"ring_p90_m",2.8}};
}

QVariantMap sector(const QVariantList &points)
{
    return {{"radius_m",2}, {"noise_m",.08}, {"depth_p10_m",1.}, {"depth_p90_m",4.},
            {"reference_q",1.}, {"day",120}, {"solar_deg",35}, {"points",points}};
}

QVariantMap entry(int id, const QString &outcome = "blank", qint64 hours = 8, int ageDays = 1)
{
    const auto end = now - ageDays * 24 * hour;
    return {{"id",id}, {"sessionId",id}, {"lake",0}, {"placeId",7}, {"rod",1}, {"slot",1},
            {"outcome",outcome}, {"startedMs",end-hours*hour}, {"endedMs",end}};
}

QVariantMap row(const QVariantMap &result, const QString &id = "A")
{
    for (const auto &v : result.value("rows").toList())
        if (v.toMap().value("id") == id) return v.toMap();
    return {};
}

#ifdef OBP_FIRMWARE_DIR
QString modelRoot() { return QStringLiteral(OBP_FIRMWARE_DIR) + "/tools/carpspot"; }
#endif
}

class CarpSpotModelTest : public QObject {
    Q_OBJECT
private slots:
    void baseline()
    {
        QString error = "old";
        auto s = sector({patch()});
        s["depth_p90_m"] = 1.;
        const auto result = CarpSpot::rank(s, {}, -1, now, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(result.value("order").toList(), QVariantList{"A"});
        const auto a = row(result);
        QCOMPARE(a["name"], patch()["name"]);
        QCOMPARE(a["slot"].toInt(), 3);
        QCOMPARE(a["tag"].toString(), "keep");
        QCOMPARE(a["score"].toDouble(), 35.);
        QCOMPARE(a["finalScore"].toDouble(), 35.);
        QCOMPARE(a["low"].toDouble(), 30.);
        QCOMPARE(a["high"].toDouble(), 100.);
        QCOMPARE(a["support"].toDouble(), 30.);
        QCOMPARE(a["terms"].toMap()["climate"].toDouble(), 5.);
        QCOMPARE(a["evidence"].toMap()["depth"].toDouble(), 0.);
        QCOMPARE(a["historyWeight"].toDouble(), 0.);
    }

    void diagnosticsAndBoundaries()
    {
        auto a = patch(), b = patch("B", 0, 4.), c = patch("C", 0, -.01);
        a["error_m"] = 2.;
        auto result = CarpSpot::rank(sector({c,b,a}), {}, 0, now);
        QCOMPARE(result["order"].toList(), (QVariantList{"A","B"}));
        QCOMPARE(row(result,"C")["flags"].toList(), QVariantList{"near_duplicate"});
        a["access"] = "blocked";
        b["coverage"] = .59999;
        c["vegetation"] = QVariantMap{{"quality",.6}, {"core",.6}, {"ring",1.}};
        result = CarpSpot::rank(sector({a,b,c}), {}, 0, now);
        QVERIFY(!result.isEmpty());
        QVERIFY(result["order"].toList().isEmpty());
        QCOMPARE(row(result)["flags"].toList(), QVariantList{"blocked"});
        QCOMPARE(row(result,"B")["flags"].toList(), QVariantList{"rescan"});
        QCOMPARE(row(result,"C")["flags"].toList(), QVariantList{"check_rig"});
        b["coverage"] = .6;
        b["error_m"] = 2.;
        QCOMPARE(CarpSpot::rank(sector({a,b,c}), {}, 0, now)["order"].toList(), QVariantList{"B"});
    }

    void malformedSurvey()
    {
        const QVariantMap rejected{{"depth_q", true}, {"error_m",-1}, {"ring_p90_m",1.7},
            {"coverage","0.8"}, {"depth_m",std::numeric_limits<double>::quiet_NaN()},
            {"id",1}, {"placeId",.5}, {"lat",-100.}, {"vegetation",QVariantMap{}}};
        QString error;
        for (auto it = rejected.cbegin(); it != rejected.cend(); ++it) {
            auto a = patch();
            a[it.key()] = it.value();
            QVERIFY2(CarpSpot::rank(sector({a}), {}, 0, now, &error).isEmpty(), qPrintable(it.key()));
            QVERIFY(!error.isEmpty());
        }
        QVERIFY(CarpSpot::rank(sector({patch(), patch()}), {}, 0, now).isEmpty());
        QVERIFY(CarpSpot::rank(sector({}), {}, 0, now).isEmpty());
        QVERIFY(CarpSpot::rank(sector({patch()}), {}, 10, now).isEmpty());
        QVERIFY(CarpSpot::rank(sector({patch()}), {}, 0, 0).isEmpty());
    }

    void historicalIntervals()
    {
        auto a = patch();
        auto otherLake = entry(3, "carp"), otherPlace = entry(4, "carp");
        otherLake["lake"] = 1;
        otherPlace["placeId"] = 8;
        auto first = entry(1, "blank", 8, 180);
        const QVariantList events{first, first, otherLake, otherPlace, entry(5,"feed"), entry(6,"active"),
                                  entry(7,"later"), entry(8,"carp",1,0), entry(9,"carp",0,2)};
        const auto result = row(CarpSpot::rank(sector({a}), events, 0, now));
        QCOMPARE(result["historySessions"].toInt(), 1);
        QCOMPARE(result["historyHours"].toDouble(), 8.);
        QCOMPARE(result["historyWeight"].toDouble(), .05);
        QCOMPARE(result["historyCarp"].toInt(), 0);
        const auto score = result["score"].toDouble();
        QCOMPARE(result["historyScore"].toDouble(), .75 * score);
        QCOMPARE(result["finalScore"].toDouble(), .9875 * score);
        QCOMPARE(result["finalLow"].toDouble(), .9875 * result["low"].toDouble());
        QCOMPARE(result["finalHigh"].toDouble(), .9875 * result["high"].toDouble());
        a["placeId"] = 0;
        QCOMPARE(row(CarpSpot::rank(sector({a}), events, 0, now))["finalScore"].toDouble(), score);
        a["placeId"] = 7;
        QCOMPARE(row(CarpSpot::rank(sector({a}), events, -1, now))["finalScore"].toDouble(), score);
        auto conflict = first;
        conflict["outcome"] = "carp";
        QVERIFY(CarpSpot::rank(sector({a}), {first,conflict}, 0, now).isEmpty());
        conflict["id"] = 2;
        QVERIFY(CarpSpot::rank(sector({a}), {first,conflict}, 0, now).isEmpty());
        conflict["rod"] = 2;
        auto simultaneous = row(CarpSpot::rank(sector({a}), {first,conflict}, 0, now));
        QCOMPARE(simultaneous["historySessions"].toInt(), 1);
        QCOMPARE(simultaneous["historyHours"].toDouble(), 16.);
        QCOMPARE(simultaneous["historyCarp"].toInt(), 1);
    }

    void temperatureAndHistoryCaps()
    {
        auto s = sector({patch()});
        auto trip = entry(1,"carp",120,1);
        auto v = row(CarpSpot::rank(s,{trip},0,now));
        const auto weight = v["historyWeight"].toDouble();
        QVERIFY(weight > .099 && weight <= .1);
        s["water"] = QVariantMap{{"quality",1.}, {"age_h",0}, {"c",16.}};
        auto adjusted = [&] { return row(CarpSpot::rank(s,{trip},0,now))["historyWeight"].toDouble(); };
        QCOMPARE(adjusted(), weight*.6);
        trip["telemetry"] = QVariantMap{{"waterC",16.}, {"waterCAtMs",trip["startedMs"].toLongLong()+5000}};
        QCOMPARE(adjusted(), weight);
        trip["telemetry"] = QVariantMap{{"waterC",16.}, {"waterCAtMs",trip["startedMs"].toLongLong()+5001}};
        QCOMPARE(adjusted(), weight*.6);
        trip["telemetry"] = QVariantMap{{"waterC",4.}};
        QVERIFY(adjusted() < .002);
        s["water"] = QVariantMap{{"quality",1.}, {"age_h",6}, {"c",16.}};
        QCOMPARE(adjusted(), weight);
        QVariantList many;
        for (int id=1; id<=20; ++id) many.append(entry(id,"blank",8,id));
        QCOMPARE(row(CarpSpot::rank(s,many,0,now))["historyWeight"].toDouble(), .6);
    }

    void historyBeforeSeparation()
    {
        auto a = patch(), b = patch("B", 0, 1.);
        const auto s = sector({a,b});
        QCOMPARE(CarpSpot::rank(s,{},0,now)["order"].toList(), QVariantList{"A"});
        const auto result = CarpSpot::rank(s,{entry(1)},0,now);
        QCOMPARE(result["order"].toList(), QVariantList{"B"});
        QCOMPARE(row(result)["flags"].toList(), QVariantList{"near_duplicate"});
        QCOMPARE(row(result)["score"], row(result,"B")["score"]);
        QVERIFY(row(result)["finalScore"].toDouble() < row(result,"B")["finalScore"].toDouble());
        a["access"] = "unknown";
        QCOMPARE(CarpSpot::rank(sector({a,b}),{entry(1,"carp",2)},0,now)["order"].toList(), QVariantList{"B"});
    }

#ifdef OBP_FIRMWARE_DIR
    void firmwareExample()
    {
        QFile json(modelRoot() + "/example.json");
        if (!json.exists()) QSKIP("OpenBaitPilot example.json is not available");
        QVERIFY(json.open(QIODevice::ReadOnly));
        auto s = QJsonDocument::fromJson(json.readAll()).toVariant().toMap();
        auto result = CarpSpot::rank(s,{},0,now);
        QCOMPARE(result["order"].toList(), (QVariantList{"A","B","D","C"}));
        QCOMPARE(result["target"].toDouble(), .205);
        QCOMPARE(row(result)["score"].toDouble(), 83.59576280547495);
        QCOMPARE(row(result)["support"].toDouble(), 91.92197282485925);
        s["day"] = 245;
        result = CarpSpot::rank(s,{},0,now);
        QCOMPARE(result["overlap"].toList(), (QVariantList{"A","D"}));
        QCOMPARE(result["weight_sensitive"].toList(), QVariantList{"A"});
        QCOMPARE(row(result,"B")["score"].toDouble(), 77.6190898184633);
    }

    void pythonReference()
    {
        const auto python = QStandardPaths::findExecutable("python3");
        if (python.isEmpty() || !QFile::exists(modelRoot()+"/history.py") || !QFile::exists(modelRoot()+"/model.py"))
            QSKIP("Python reference models are not installed");
        const auto script = QString::fromUtf8(R"PY(
import csv, io, json, model, history
s = json.load(open("example.json", encoding="utf-8"))
at = 1798452000000
stream = io.StringIO()
writer = csv.DictWriter(stream, fieldnames=sorted(history.COLUMNS))
writer.writeheader()
records = []
for i, result in enumerate(("carp", "other", "lost", "blank", "miss", "carp"), start=1):
    end = at - i*86400000
    start = end - i*3600000
    data = {"waterC":13+i, "waterCAtMs":start} if i!=4 else {}
    records.append(dict(lake=0, placeId=7, id=i, sessionId=i, rod=1, outcome=result,
                        startedMs=start, endedMs=end, telemetry=data))
    writer.writerow(dict(lake=0, place_id=7, entry_id=i, session_id=i, rod=1, outcome=result,
                         start_utc_ms=start, end_utc_ms=end, telemetry_json=json.dumps(data)))
for day, t in [(120,14), (205,28), (245,19), (1,5), (366,12)]:
    s["day"] = day
    s["water"]["c"] = t
    s["weather"]["wind"]["air_c"] = t+4
    s["points"][0]["placeId"] = 7
    baseline = model.rank(s)
    score = next(r["score"] for r in baseline["rows"] if r["id"] == "A")
    stream.seek(0)
    adjusted = history.adjust(stream,0,7,score,at,t)
    print(json.dumps([s,baseline,records,adjusted]))
)PY");
        QProcess process;
        process.setWorkingDirectory(modelRoot());
        process.start(python, {"-B", "-c", script});
        QVERIFY(process.waitForFinished(30000));
        QVERIFY2(process.exitCode()==0, process.readAllStandardError().constData());
        const auto lines = process.readAllStandardOutput().trimmed().split('\n');
        QCOMPARE(lines.size(), 5);
        for (const auto &line : lines) {
            const auto test = QJsonDocument::fromJson(line).toVariant().toList();
            QCOMPARE(test.size(), 4);
            const auto s = test[0].toMap(), reference = test[1].toMap(), adjusted = test[3].toMap();
            const auto baseline = CarpSpot::rank(s,{},0,now);
            QCOMPARE(baseline["target"].toDouble(), reference["target"].toDouble());
            for (const auto key : {"order", "overlap", "weight_sensitive"})
                QCOMPARE(baseline[key].toList(), reference[key].toList());
            for (const auto &v : reference["rows"].toList()) {
                const auto expected = v.toMap(), actual = row(baseline,expected["id"].toString());
                QCOMPARE(actual["flags"].toList(),expected["flags"].toList());
                for (const auto key : {"score", "low", "high", "support"})
                    QCOMPARE(actual[key].toDouble(),expected[key].toDouble());
                for (const auto key : {"terms", "evidence"})
                    for (const auto &name : expected[key].toMap().keys())
                        QCOMPARE(actual[key].toMap()[name].toDouble(), expected[key].toMap()[name].toDouble());
            }
            const auto a = row(CarpSpot::rank(s,test[2].toList(),0,now));
            QCOMPARE(a["finalScore"].toDouble(), adjusted["final_score"].toDouble());
            QCOMPARE(a["historyWeight"].toDouble(), adjusted["weight"].toDouble());
            QCOMPARE(a["historyScore"].toDouble(), adjusted["history_score"].toDouble());
            QCOMPARE(a["historyHours"].toDouble(), adjusted["rod_hours"].toDouble());
            QCOMPARE(a["historySessions"].toInt(), 6);
            QCOMPARE(a["historyBites"].toInt(), 5);
            QCOMPARE(a["historyCarp"].toInt(), 2);
            QVERIFY(a["finalLow"].toDouble() <= a["finalScore"].toDouble());
            QVERIFY(a["finalHigh"].toDouble() >= a["finalScore"].toDouble());
        }
    }
#endif
};

QTEST_GUILESS_MAIN(CarpSpotModelTest)
#include "carpspot_model_test.moc"
