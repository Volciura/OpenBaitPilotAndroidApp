#include "carpspot_survey.h"

#include <QtTest>
#include <cmath>

namespace {
using CarpSpot::Sample;
constexpr qint64 now = 1760000000000;
constexpr double north = 110574.27582159435, east = 111319.49079327358;

Sample fix(double x, double y, double z)
{
    return {y / north, 30 + x / east, z};
}

QVariantMap target(double x, double y, const QString &id = "A")
{
    const auto p = fix(x, y, 0);
    return {{"id", id}, {"lat", p.lat}, {"lon", p.lon}, {"placeId", 42}, {"slot", 3},
            {"name", "Бровка"}, {"access", "clear"}, {"bottom", 1.0}};
}

QVector<Sample> sector()
{
    QVector<Sample> samples;
    for (int y = 0; y < 19; ++y) {
        for (int i = 0; i < 19; ++i) {
            const int x = y % 2 ? 18 - i : i;
            samples.append(fix(x, y, x + 1));
        }
    }
    return samples;
}

QVariantMap candidate(const QVariantMap &result)
{
    for (const auto &row : result.value("points").toList())
        if (row.toMap().value("id") == "A") return row.toMap();
    return {};
}
} // namespace

class CarpSpotSurveyTest : public QObject {
    Q_OBJECT
private slots:
    void observedCellsAndNamedPlaces()
    {
        const auto track = sector();
        const auto center = target(9, 9);
        const auto exact = target(9.14, 9.21, "B");
        const QVariantList targets{center, target(9, 9, "copy"), exact, target(800, 700, "outside")};
        QString error = "old";
        const auto result = CarpSpot::survey(track, targets, 2, .08, now, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(result.value("depth_p10_m").toDouble(), 2.);
        QCOMPARE(result.value("depth_p90_m").toDouble(), 18.);
        QCOMPARE(result.value("reference_q").toDouble(), .5);
        const auto points = result.value("points").toList();
        QCOMPARE(points.size(), track.size() + 1);
        QSet<QString> ids;
        for (const auto &v : points) {
            const auto p = v.toMap();
            QCOMPARE(p.value("access").toString(), "unknown");
            QVERIFY(!p.contains("bottom") && !p.contains("vegetation") && !p.contains("thermal"));
            ids.insert(p.value("id").toString());
        }
        QCOMPARE(ids.size(), points.size());
        QVERIFY(!ids.contains("copy") && !ids.contains("outside"));
        const auto p = candidate(result);
        QVERIFY(!p.isEmpty());
        QCOMPARE(p.value("depth_m").toDouble(), 10.);
        QCOMPARE(p.value("span_m").toDouble(), 2.);
        QCOMPARE(p.value("coverage").toDouble(), 1.);
        QCOMPARE(p.value("depth_q").toDouble(), .7);
        QCOMPARE(p.value("error_m").toDouble(), 0.);
        QCOMPARE(p.value("placeId").toInt(), 42);
        QCOMPARE(p.value("slot").toInt(), 3);
        QCOMPARE(p.value("name").toString(), "Бровка");
        QCOMPARE(points[1].toMap().value("lat"), exact.value("lat"));
        QCOMPARE(points[1].toMap().value("lon"), exact.value("lon"));
        QVERIFY(std::abs(points[1].toMap().value("x_m").toDouble() - 9.14) < 1e-6);
        QVERIFY(std::abs(points[1].toMap().value("y_m").toDouble() - 9.21) < 1e-6);
        QVERIFY(!result.contains("water"));
        const auto wider = candidate(CarpSpot::survey(track, {center}, 4, .08, now));
        QVERIFY(wider.value("coverage").toDouble() < 1.);
    }

    void equalAreaAndCoverage()
    {
        auto track = sector();
        for (int i = 0; i < 1500; ++i) track.append(fix(9, 9, 99));
        const auto p = candidate(CarpSpot::survey(track, {target(9, 9)}, 2, .08, now));
        QCOMPARE(p.value("depth_m").toDouble(), 10.);
        const auto edge = candidate(CarpSpot::survey(track, {target(0, 9)}, 2, .08, now));
        QVERIFY(edge.value("depth_q").toDouble() <= .5);
        QVERIFY(edge.value("coverage").toDouble() < .6);

        track.clear();
        for (int i = 0; i < 19; ++i) track.append(fix(i, 0, i + 1));
        const auto narrow = CarpSpot::survey(track, {target(9, 0)}, 2, .08, now);
        QCOMPARE(narrow.value("reference_q").toDouble(), 0.);
        const auto line = candidate(narrow);
        QVERIFY(!line.isEmpty());
        QCOMPARE(line.value("coverage").toDouble(), .08); // eight of 100 ring cells
        QCOMPARE(line.value("depth_q").toDouble(), .5);
        QCOMPARE(line.value("span_m").toDouble(), 3.2);
    }

    void repeatedTracks()
    {
        auto track = sector();
        for (int i = track.size() - 1; i >= 0; --i) {
            auto repeat = track.at(i);
            repeat.depthM += .25;
            track.append(repeat);
        }
        const QVariantList targets{target(9, 9)};
        const auto mismatch = candidate(CarpSpot::survey(track, targets, 2, .08, now));
        QCOMPARE(mismatch.value("depth_q").toDouble(), 0.);
        const auto stable = candidate(CarpSpot::survey(track, targets, 2, .15, now));
        QCOMPARE(stable.value("depth_q").toDouble(), 1.);
        QCOMPARE(stable.value("depth_m").toDouble(), 10.125);
    }

    void driftCorrectedTemperature()
    {
        auto track = sector();
        for (int i = track.size() - 1; i >= 0; --i) {
            const auto repeat = track.at(i);
            track.append(repeat);
        }
        const QVariantList targets{target(9, 9)};
        for (int i = 0; i < track.size(); ++i) {
            auto &s = track[i];
            const bool warm = std::hypot((s.lon - 30.) * east - 9, s.lat * north - 9) < 2.01;
            s.utcMs = now - (track.size() - i) * 1000;
            s.temperatureC = 15. + .001 * i + (warm ? 1 : 0);
        }
        const auto result = CarpSpot::survey(track, targets, 2, .08, now);
        const auto water = result.value("water").toMap();
        QVERIFY(!water.isEmpty());
        QVERIFY(std::abs(water.value("age_h").toDouble() - .1004166667) < 1e-6);
        const auto local = candidate(result).value("thermal").toMap();
        QVERIFY(!local.isEmpty());
        QCOMPARE(local.value("delta_c").toDouble(), 1.);
        QCOMPARE(local.value("error_c").toDouble(), .25);
        QVERIFY(local.value("age_h").toDouble() > 0);
        QVERIFY(!CarpSpot::survey(track, targets, 2, .08, now + 7 * 3600000).contains("water"));
        QVERIFY(!CarpSpot::survey(track, targets, 2, .08, now - 3600000).contains("water"));
        track.resize(track.size() / 2);
        const auto single = CarpSpot::survey(track, targets, 2, .08, now);
        QVERIFY(single.contains("water"));
        QVERIFY(!candidate(single).contains("thermal"));
        for (auto &s : track) s.utcMs = 1000;
        QVERIFY(!CarpSpot::survey(track, targets, 2, .08, now).contains("water"));
    }

    void invalidInputAndDateLine()
    {
        QString error;
        QVERIFY(CarpSpot::survey({}, {}, 2, .08, now, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(CarpSpot::survey({fix(1, 2, 1)}, {}, 2, .08, now).isEmpty());
        QVERIFY(CarpSpot::survey(sector(), {}, 0, .08, now).isEmpty());
        QVERIFY(CarpSpot::survey(sector(), {}, 2, qQNaN(), now).isEmpty());
        auto track = sector();
        track.prepend({0, 0, 2});
        track.prepend({0, 12, qQNaN()});
        track.append({60, 33, 2});
        QVERIFY(CarpSpot::survey(track, {}, 2, .08, now).isEmpty());
        track.removeLast();
        track.removeFirst();
        track.removeFirst();
        for (auto &s : track) s.lon = std::remainder(s.lon + 149.99995, 360.);
        const auto across = CarpSpot::survey(track, {}, 2, .08, now, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(across.value("points").toList().size(), track.size());
    }
};

QTEST_GUILESS_MAIN(CarpSpotSurveyTest)
#include "carpspot_survey_test.moc"
