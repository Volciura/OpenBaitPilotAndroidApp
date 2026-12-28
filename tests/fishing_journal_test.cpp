#include "fishing_journal.h"
#include <QDateTime>
#include <QTemporaryDir>
#include <QtTest>

namespace {
constexpr qint64 hour = 3600000;

QVariantMap waypoint(int slot, double lat, double lon = 30.0)
{
    return {{"number", slot}, {"latitude", lat}, {"longitude", lon}, {"approachSide", 1}};
}

QVariantMap deployment(int rod, double lat, qint64 ms)
{
    return {{"rod", rod}, {"slot", 1}, {"lat", lat}, {"lon", 30.0}, {"timeMs", ms}};
}
}

class FishingJournalTest : public QObject {
    Q_OBJECT
private slots:
    void survivesRestartAndMove()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto file = root.filePath("trips/journal.sqlite");
        const auto start = QDateTime::currentMSecsSinceEpoch() - 72*hour;
        int original, first, session;
        {
            FishingJournal j(file);
            QVERIFY2(j.error().isEmpty(), qPrintable(j.error()));
            QVERIFY(j.startSession(0, "Рыбалка", 3, start));
            QVERIFY(!j.startSession(1, "Дубликат", 2));
            session = j.session().value("id").toInt();
            j.observeWaypoints(0, {waypoint(0, 49.0), waypoint(1, 50.0)});
            QCOMPARE(j.places().size(), 1);
            original = j.waypoints().first().toMap().value("placeId").toInt();
            QVERIFY(j.deploy(deployment(1, 50.0, start + hour)));
            first = j.rods().first().toMap().value("entryId").toInt();
            QVERIFY(first);
            QVERIFY(!j.entries().first().toMap().contains("actualLat"));
            QVERIFY(!j.entries().first().toMap().contains("actualLon"));
            QCOMPARE(j.stats().value("bites").toInt(), 0);
        }
        FishingJournal j(file);
        QCOMPARE(j.session().value("id").toInt(), session);
        QCOMPARE(j.rods().size(), 3);
        QCOMPARE(j.rods().first().toMap().value("entryId").toInt(), first);
        QVERIFY(j.stats().value("activeHours").toDouble() >= 71);
        QVERIFY(j.result(first, {{"outcome","blank"}, {"timeMs",start + 3*hour}}));
        j.observeWaypoints(0, {waypoint(1, 50.00001), waypoint(2, 50.00002)});
        j.observeWaypoints(0, {waypoint(1, 50.00001), waypoint(2, 50.00002)});
        QCOMPARE(j.places().size(), 3);
        QCOMPARE(j.nearby(0, 50.0, 30.0).size(), 3);
        QCOMPARE(j.nearby(0, 50.0, 30.0).first().toMap().value("currentSlot").toInt(), 0);
        QCOMPARE(j.nearby(0, 50.0, 30.0).first().toMap().value("lastSlot").toInt(), 1);
        auto after = j.waypoints().first().toMap().value("placeId").toInt();
        QVERIFY(after != original);
        QVERIFY(j.deploy(deployment(1, 50.00001, start + 5*hour)));
        const auto second = j.entries().first().toMap().value("id").toInt();
        QVERIFY(j.result(second, {{"outcome","carp"}, {"weightKg", 4.5}, {"timeMs",start + 7*hour}}));
        QCOMPARE(j.statistics(0, original).value("blank").toInt(), 1);
        QCOMPARE(j.statistics(0, original).value("bites").toInt(), 0);
        QCOMPARE(j.statistics(0, after).value("carp").toInt(), 1);
        QCOMPARE(j.statistics(0, after).value("blank").toInt(), 0);
        QCOMPARE(j.stats().value("activeHours").toDouble(), 4.);
        QCOMPARE(j.stats().value("weightKg").toDouble(), 4.5);
        QCOMPARE(j.stats().value("maxKg").toDouble(), 4.5);
        QCOMPARE(j.stats().value("confirmedHours").toDouble(), 4.);
        QVERIFY(j.endSession());
        QVERIFY(j.session().isEmpty());
        QVERIFY(j.startSession(0, "", 2));
        j.observeWaypoints(0, {waypoint(3, 50.)});
        QCOMPARE(j.waypoints().first().toMap().value("placeId").toInt(), original);
        QCOMPARE(j.statistics(0, original).value("blank").toInt(), 1);
        QCOMPARE(j.stats().value("blank").toInt(), 0);
        QCOMPARE(j.entries().last().toMap().value("slot").toInt(), 1);
        j.observeWaypoints(1, {waypoint(1, 50.)});
        QCOMPARE(j.nearby(1, 50., 30.).size(), 1);
        auto different = j.nearby(1, 50., 30.).first().toMap().value("id").toInt();
        QVERIFY(different != original);
        QVERIFY(!j.edit(first, {{"placeId",different}}));
        QVERIFY(j.renamePlace(original, "Ровное дно"));
        QCOMPARE(j.entries().last().toMap().value("name").toString(), "Ровное дно");
    }

    void outcomesAndEffort()
    {
        const auto start = QDateTime::currentMSecsSinceEpoch() - 24*hour;
        FishingJournal j(":memory:");
        QVERIFY(j.startSession(2, "Озеро", 2, start));
        QVERIFY(!j.deploy(deployment(1, 50.0, start-1)));
        QVERIFY(!j.deploy(deployment(3, 50.0, start)));
        QVERIFY(j.deploy(deployment(1, 50.0, start)));
        const auto first = j.entries().first().toMap().value("id").toInt();
        auto feed = deployment(1, 50.0, start + hour);
        feed["feedOnly"] = true;
        QVERIFY(j.deploy(feed));
        QCOMPARE(j.rods().first().toMap().value("entryId").toInt(), first);
        QCOMPARE(j.stats().value("deployments").toInt(), 1);
        QVERIFY(j.deploy(deployment(1, 50.1, start + 3*hour)));
        const int second = j.entries().first().toMap().value("id").toInt();
        QCOMPARE(j.stats().value("later").toInt(), 1);
        QCOMPARE(j.stats().value("bites").toInt(), 0);
        QVERIFY(!j.result(first, {{"outcome","carp"}, {"timeMs",start + 4*hour}}));
        QVERIFY(j.result(first, {{"outcome","miss"}, {"timeMs",start + 2*hour}}));
        QVERIFY(j.result(second, {{"outcome","lost"}, {"timeMs",start + 5*hour}}));
        QCOMPARE(j.stats().value("bites").toInt(), 2);
        QCOMPARE(j.stats().value("activeHours").toDouble(), 4.);
        QVERIFY(!j.result(first, {{"outcome","carp"}, {"weightKg",-1}}));
        QVERIFY(j.edit(second, {{"outcome","other"}, {"species","Лещ"}, {"weightKg",1.3}}));
        QCOMPARE(j.stats().value("lost").toInt(), 0);
        QCOMPARE(j.stats().value("other").toInt(), 1);
        QCOMPARE(j.stats().value("weightKg").toDouble(), 1.3);
        QVERIFY(j.deploy(deployment(2, 50., start + 12*hour)));
        QVERIFY(j.endSession());
        QCOMPARE(j.sessions().first().toMap().value("later").toInt(), 1);
        QCOMPARE(j.sessions().first().toMap().value("confirmedHours").toDouble(), 4.);
        QCOMPARE(j.sessions().first().toMap().value("bites").toInt(), 2);
        const int late = j.entries().first().toMap().value("id").toInt();
        QVERIFY(j.result(late, {{"outcome","carp"}, {"timeMs",start+17*hour}}));
        QCOMPARE(j.statistics(0,0).value("activeHours").toDouble(), 9.);
        QCOMPARE(j.statistics(0,0).value("bites").toInt(), 3);
    }

    void offlineEvents()
    {
        QTemporaryDir root;
        const auto path = root.filePath("fish.db");
        const auto start = QDateTime::currentMSecsSinceEpoch() - 5*hour;
        QVariantMap event{{"kind","drop"}, {"lake",4}, {"slot",1}, {"latitude",50.},
                          {"longitude",30.}, {"utcMs",start+hour}, {"actualLatitude",50.0001},
                          {"actualLongitude",30.0002}, {"side",1}, {"flags",17},
                          {"telemetry",QVariantMap{{"depthM", 3.5}}}};
        int tripId, pendingId;
        {
            FishingJournal j(path);
            QVERIFY(j.startSession(4, "Летняя", 2, start));
            tripId = j.session().value("id").toInt();
            QVERIFY(j.endSession());
            QVERIFY(j.importEvent("sd1", 1, event));
            QVERIFY(!j.importEvent("sd1", 3, event));
            QVERIFY(j.importEvent("sd1", 1, event));
            QCOMPARE(j.cursor("sd1"), 1u);
            QCOMPARE(j.pending().size(), 1);
            QCOMPARE(j.entries().size(), 0);
            pendingId = j.pending().first().toMap().value("id").toInt();
            j.observeWaypoints(4, {waypoint(1, 51.)});
            event["kind"] = "save";
            QVERIFY(j.importEvent("sd1", 2, event));
            QVERIFY(j.importEvent("sd1", 3, {{"kind", "gap"}}));
            QCOMPARE(j.gaps(), 1);
        }
        FishingJournal j(path);
        QCOMPARE(j.cursor("sd1"), 3u);
        QCOMPARE(j.pending().size(), 1);
        QCOMPARE(j.waypoints().first().toMap().value("lat").toDouble(), 51.);
        QVariantMap claim{{"pendingId", pendingId}, {"sessionId", tripId}, {"rod", 5},
                          {"lat", 99.0}, {"slot", 3}};
        QVERIFY(!j.deploy(claim));
        QCOMPARE(j.pending().size(), 1);
        claim["rod"] = 1;
        QVERIFY2(j.deploy(claim),qPrintable(j.error()));
        QVERIFY(!j.deploy(claim));
        QCOMPARE(j.pending().size(), 0);
        QCOMPARE(j.entries().size(), 1);
        const auto item = j.entries().first().toMap();
        QCOMPARE(item.value("slot").toInt(), 1);
        QCOMPARE(item.value("lat").toDouble(), 50.);
        QCOMPARE(item.value("actualLat").toDouble(), 50.0001);
        QCOMPARE(item.value("actualLon").toDouble(), 30.0002);
        QCOMPARE(item.value("telemetry").toMap().value("depthM").toDouble(), 3.5);
        QCOMPARE(item.value("outcome").toString(), "later");
        QCOMPARE(j.waypoints().first().toMap().value("lat").toDouble(), 51.);
        event["kind"] = "drop";
        QVERIFY(j.importEvent("sd2", 1, event));
        QCOMPARE(j.pending().size(), 1);
        QVERIFY(j.dismiss(j.pending().first().toMap().value("id").toInt()));
        QCOMPARE(j.pending().size(), 0);
        QCOMPARE(j.entries().size(), 1);
        event["slot"] = 0;
        event["kind"] = "save";
        QVERIFY(j.importEvent("sd2", 2, event));
        event["flags"] = 4;
        event["lake"] = 255;
        QVERIFY(j.importEvent("sd2", 3, event));
        QCOMPARE(j.places().size(), 2);
    }

    void explicitAssociationAndExport()
    {
        QTemporaryDir root;
        FishingJournal j(root.filePath("fish.db"));
        j.observeWaypoints(3, {waypoint(1, 50.), waypoint(2, 50.0001)});
        auto nearby = j.nearby(3, 50., 30.);
        const auto other = nearby.last().toMap().value("id").toInt();
        const auto t = QDateTime::currentMSecsSinceEpoch() - hour;
        QVERIFY(j.startSession(3, "Тест", 2, t));
        auto data = deployment(1, 50., t);
        data["placeId"] = other;
        data["note"] = "=опасно, \"строка\"";
        data["extra"] = QVariantMap{{"bait","кукуруза"}};
        QVERIFY(j.deploy(data));
        QCOMPARE(j.waypoints().first().toMap().value("placeId").toInt(), other);
        QCOMPARE(j.entries().first().toMap().value("lat").toDouble(), 50.);
        QCOMPARE(j.entries().first().toMap().value("placeId").toInt(), other);
        const auto csv = root.filePath("journal.csv");
        QVERIFY2(j.exportCsv(QUrl::fromLocalFile(csv)), qPrintable(j.error()));
        QFile file(csv);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(bytes.contains("50.0000000,30.0000000,,,"));
        QVERIFY(bytes.contains("\"'=опасно, \"\"строка\"\"\""));
        QVERIFY(bytes.contains("кукуруза"));
    }
};
QTEST_GUILESS_MAIN(FishingJournalTest)
#include "fishing_journal_test.moc"
