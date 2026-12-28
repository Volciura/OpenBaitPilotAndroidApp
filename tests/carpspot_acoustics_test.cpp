#include "carpspot_acoustics.h"
#include "carpspot_advisor.h"
#include "fishing_journal.h"
#include "fishing_sync.h"

#include <QtTest>
#include <cmath>

using namespace CarpSpot;
namespace {
Sample sample(int x, int y, bool hard, bool grass)
{
    Sample s{y / 110574.27582, 30 + x / 111319.49079, 2.};
    auto &e = s.echo;
    e.stepM = .01;
    e.frequencyKhz = 710;
    e.mode = "710/10/0";
    e.codes.fill(20, 500);
    e.codes[199] = e.codes[201] = hard ? 155 : 105;
    e.codes[200] = hard ? 225 : 140;
    e.codes[409] = e.codes[411] = hard ? 120 : 60;
    e.codes[410] = hard ? 168 : 80;
    if (grass) std::fill(e.codes.begin()+170, e.codes.begin()+199, 70);
    return s;
}

QVector<Sample> scan(QString *)
{
    QVector<Sample> samples;
    for (int y=0;y<13;++y) for (int x=0;x<17;++x) {
        const auto s=sample(x,y,x>=9,y>=10);
        samples << s << s << s;
    }
    return samples;
}
QVariantMap find(const QVariantList &points, int x, int y)
{
    for (const auto &v : points) {
        const auto p=v.toMap();
        if (qRound(p.value("x_m").toDouble())==x && qRound(p.value("y_m").toDouble())==y) return p;
    }
    return {};
}
}

class AcousticsTest : public QObject {
    Q_OBJECT
private slots:
    void fromRawToGrid()
    {
        const auto s=survey(scan(nullptr),{},2,.1,1760000000000);
        const auto stats=s["echoStats"].toMap();
        QCOMPARE(stats["valid"].toInt(), 663);
        QCOMPARE(stats["paired"].toInt(), 663);
        const auto points=s["points"].toList();
        auto test=find(points,7,6);
        QVERIFY(!test.contains("bottom"));
        QCOMPARE(test["vegetation"].toMap()["core"].toDouble(),0.);
        QVERIFY(test["vegetation"].toMap()["ring"].toDouble()>0.);
        const auto r=find(points,7,12);
        QVERIFY(r.value("vegetation").toMap().value("core").toDouble()>.9);
        QCOMPARE(r.value("echo").toMap().value("heightCm").toDouble(),30.);
        QVERIFY(!r.value("echo").toMap().contains("signal"));
        const auto soft=find(points,4,5).value("echo").toMap();
        const auto hard=find(points,12,5).value("echo").toMap();
        EchoCalibration c;
        QVERIFY(c.add(soft,"soft"));
        c.apply(test);
        QVERIFY(!test.contains("bottom"));
        QVERIFY(c.add(hard,"hard"));
        c.apply(test);
        QCOMPARE(test.value("bottom").toMap().value("center").toDouble(),0.);
        QCOMPARE(test.value("bottom").toMap().value("p90").toDouble(),1.);
        QCOMPARE(c.hardness(hard),1.);
        for (const auto &entry:QVariantMap{{"mode",2},{"depth",3.},{"paired",false}}.asKeyValueRange()) {
            auto mismatch=soft;
            mismatch[entry.first]=entry.second;
            QVERIFY(std::isnan(c.hardness(mismatch)));
        }
        EchoCalibration wrong;
        QVERIFY(wrong.add(soft,"hard") && wrong.add(hard,"soft"));
        QVERIFY(std::isnan(wrong.hardness(soft)));
        QVERIFY(!wrong.add(r["echo"].toMap(),"soft"));
    }

    void badDataAndMixedSettings()
    {
        auto samples=scan(nullptr);
        for (int i=0;i<samples.size();++i) {
            if (i%2) samples[i].echo.mode="changed gain";
        }
        auto s=survey(samples,{},2,.1,1760000000000);
        const auto p=find(s["points"].toList(),5,5);
        QVERIFY(!p.contains("vegetation"));
        QVERIFY(!p["echo"].toMap().contains("signal"));
        for (auto &v:samples) v.echo.damaged=true;
        s=survey(samples,{},2,.1,1760000000000);
        QCOMPARE(s.value("echoStats").toMap().value("valid").toInt(),0);
        for (const auto &v:s["measured"].toList()) {
            const auto m=v.toMap();
            QVERIFY(m.contains("depth") && !m.contains("first") && !m.contains("cover"));
        }
        samples=scan(nullptr);
        for (auto &v:samples) v.echo.frequencyKhz=0;
        s=survey(samples,{},2,.1,1760000000000);
        QVERIFY(!find(s["points"].toList(),5,5).value("echo").toMap().contains("signal"));
    }

    void pairedFrequencyIsOnlyADiagnostic()
    {
        auto samples=scan(nullptr);
        const auto upper=samples;
        for (auto &s:samples) {
            s.echo.frequencyKhz=240;
            s.echo.mode="240/10/0";
            s.echo.codes.prepend(20);
            s.echo.codes.prepend(20);
            s.echo.codes.prepend(20);
            s.depthM+=.03;
        }
        samples+=upper;
        const auto result=survey(samples,{},2,.1,1760000000000);
        const auto p=find(result["points"].toList(),5,4);
        const auto e=p.value("echo").toMap();
        QCOMPARE(e["state"].toString(),QString("mixed"));
        QVERIFY(std::abs(e.value("frequencyDeltaCm").toDouble()-3)<.001);
        QVERIFY(!e.contains("signal") && !p.contains("bottom") && !p.contains("vegetation"));
    }

    void advisorAndCache()
    {
        QTemporaryDir tmp;
        FishingJournal journal(tmp.filePath("test.db"));
        FishingSync sync(journal);
        sync.observe(2,{});
        CarpSpotAdvisor a(journal,sync,tmp.path(),scan);
        a.analyze(2,a.options());
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        QVERIFY(a.echoCells().isEmpty());
        for (int layer=1;layer<=4;++layer) {
            a.setEchoLayer(layer);
            QCOMPARE(a.echoCells().size(),221);
            for (const auto &v:a.echoCells()) {
                const auto n=v.toMap()["value"].toDouble();
                QVERIFY(n>=0 && n<=1);
            }
        }
        a.setEchoLayer(5);
        QVERIFY(a.echoCells().isEmpty());
        QString low, high;
        for (const auto &v:a.rows()) {
            const auto p=v.toMap();
            const auto e=p.value("echo").toMap();
            if (!e.value("referenceOk").toBool()) continue;
            if (e.value("first").toDouble()<150) low=p["id"].toString();
            else high=p["id"].toString();
        }
        QVERIFY(!low.isEmpty() && !high.isEmpty());
        a.annotate(low,{{"probeCm","-1"}});
        QVERIFY(!a.error().isEmpty());
        a.annotate(low,{{"reference","soft"}});
        QTRY_VERIFY(!a.busy());
        QVERIFY(a.echoCells().isEmpty());
        a.annotate(high,{{"reference","hard"},{"grassCore",.08},{"probeCm","18,5"},{"sinkerCm",3},{"grassRing",.7},{"grassQuality",.8}});
        QTRY_VERIFY(!a.busy());
        QVERIFY2(a.error().isEmpty(),qPrintable(a.error()));
        QVERIFY(a.echoCells().size()>0);
        bool manual=false;
        for (const auto &v:a.rows()) {
            const auto p=v.toMap();
            if (p["id"]!=high) continue;
            manual=p["vegetation"].toMap()["core"].toDouble()==.08;
            QCOMPARE(p["annotations"].toMap()["probeCm"].toString(),QString("18,5"));
        }
        QVERIFY(manual);
        const auto calibrated=a.echoCells();
        a.clear();
        QVERIFY(a.echoCells().isEmpty());
        a.restore(2);
        QTRY_VERIFY(!a.busy());
        a.setEchoLayer(5);
        QCOMPARE(a.echoCells(),calibrated);
        a.setMapVisible(false);
        QVERIFY(a.echoCells().isEmpty());
        a.setMapVisible(true);
        a.annotate(low,{});
        QTRY_VERIFY(!a.busy());
        QVERIFY(a.echoCells().isEmpty());
        a.setEchoLayer(1);
        QVERIFY(!a.echoCells().isEmpty());
        sync.observe(4,{});
        QTRY_VERIFY(!a.busy());
        QVERIFY(a.echoCells().isEmpty());
    }
};
QTEST_GUILESS_MAIN(AcousticsTest)
#include "carpspot_acoustics_test.moc"
