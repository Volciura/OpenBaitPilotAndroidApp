#include "carpspot_echo.h"
#include <QtTest>
#include <cmath>

using namespace CarpSpot;

namespace {
void spike(EchoInput &in, double range, int value)
{
    const int p = qRound((range - in.offsetM) / in.stepM);
    in.codes[p - 1] = in.codes[p + 1] = value * 2 / 3;
    in.codes[p] = value;
}

EchoInput trace(double start = 0, double step = .01)
{
    EchoInput in;
    in.stepM = step;
    in.offsetM = start;
    in.codes.fill(20, qRound((5 - start) / step));
    spike(in, 2, 185);
    spike(in, 4.10, 112);
    return in;
}
} // namespace

class CarpSpotEchoTest : public QObject {
    Q_OBJECT
private slots:
    void cleanAndOffset()
    {
        for (const auto &in : {trace(), trace(.70), trace(.70, .02)}) {
            const auto o = analyzeEcho(in, 1.98);
            QVERIFY(!o.ambiguous && o.quality > 0 && o.quality <= 1);
            QCOMPARE(o.peakM, 2.);
            QCOMPARE(o.peakContrast, 165.);
            QCOMPARE(o.widthM, in.stepM * 3);
            QCOMPARE(o.tail, 0.);
            QCOMPARE(o.plantHeightM, 0.);
            QCOMPARE(o.secondM, 4.10);
            QCOMPARE(o.secondContrast, 92.);
        }
    }

    void lateScatter()
    {
        auto in = trace();
        std::fill(in.codes.begin() + 202, in.codes.begin() + 219, 80);
        const auto o = analyzeEcho(in, 2);
        QVERIFY(o.tail > .25 && o.tail < 1.);
        QCOMPARE(o.plantHeightM, 0.);
    }

    void missingAndWeakSecond()
    {
        auto in = trace();
        in.codes.resize(423);
        auto o = analyzeEcho(in, 2);
        QVERIFY(!o.ambiguous && std::isnan(o.secondContrast) && std::isnan(o.secondM));
        in = trace();
        in.codes[409] = in.codes[410] = in.codes[411] = 25;
        o = analyzeEcho(in, 2);
        QCOMPARE(o.secondContrast, 0.);
        QVERIFY(std::isnan(o.secondM));
        in.codes[410] = 255;
        QVERIFY(std::isnan(analyzeEcho(in, 2).secondContrast));
        in.codes[410] = 115; // isolated glitch
        QVERIFY(std::isnan(analyzeEcho(in, 2).secondContrast));
    }

    void connectedAndDetachedReturns()
    {
        auto in = trace();
        std::fill(in.codes.begin() + 157, in.codes.begin() + 199, 75);
        in.codes[164] = 20; // a small gap within a connected canopy
        auto o = analyzeEcho(in, 2);
        QVERIFY(!o.ambiguous);
        QCOMPARE(o.plantHeightM, .43);
        in = trace();
        spike(in, 1.52, 120); // isolated target
        QCOMPARE(analyzeEcho(in, 2).plantHeightM, 0.);
        std::fill(in.codes.begin() + 50, in.codes.begin() + 199, 165);
        o = analyzeEcho(in, 2);
        QVERIFY(o.ambiguous && std::isnan(o.plantHeightM));
    }

    void hardwareResolution()
    {
        auto in = trace();
        std::fill(in.codes.begin() + 170, in.codes.begin() + 199, 72);
        in.codes[176] = in.codes[177] = 20;
        in.stepM = .001f * 10; // Kogger resolution passes through float metres
        const auto o = analyzeEcho(in, 2);
        QVERIFY(std::abs(o.plantHeightM - .30) < .00001);
    }

    void competingFloors()
    {
        auto in = trace();
        spike(in, .95, 205);
        QVERIFY(analyzeEcho(in, 2).ambiguous); // tracker followed a multiple
        in = trace();
        spike(in, 2.45, 205);
        QVERIFY(analyzeEcho(in, 2).ambiguous); // deeper competing return
    }

    void unusable()
    {
        auto rejected = [](const EchoInput &in, double depth = 2.) {
            const auto o = analyzeEcho(in, depth);
            return o.quality == 0 && o.ambiguous && std::isnan(o.plantHeightM)
                && std::isnan(o.secondContrast);
        };
        QVERIFY(rejected({}));
        auto in = trace();
        QVERIFY(rejected(in, .1));
        QVERIFY(rejected(in, 4.98));
        QVERIFY(rejected(in, EchoFeatures::unknown));
        in.damaged = true;
        QVERIFY(rejected(in));
        in = trace();
        in.stepM = 0;
        QVERIFY(rejected(in));
        in.stepM = EchoFeatures::unknown;
        QVERIFY(rejected(in));
        in = trace();
        in.offsetM = 2.1;
        QVERIFY(rejected(in));
        in = trace();
        in.codes[200] = 255;
        QVERIFY(rejected(in));
        in.codes[199] = in.codes[200] = in.codes[201] = 250;
        QVERIFY(rejected(in));
        in.codes.fill(40);
        QVERIFY(rejected(in));
    }
};

QTEST_GUILESS_MAIN(CarpSpotEchoTest)
#include "carpspot_echo_test.moc"
