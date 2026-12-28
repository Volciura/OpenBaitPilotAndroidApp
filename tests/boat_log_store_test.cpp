#include "boat_log_store.h"
#include "autopilot_wire.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <QtEndian>
#include <cstring>
#include <limits>

namespace {
void checksum(QByteArray &b) {
    qToLittleEndian<quint32>(AutopilotWire::crc32(b.first(116)), b.data() + 116);
}

QByteArray record(quint32 index, quint32 ms = 23) {
    QByteArray bytes(120, 0);
    bytes.replace(0, 4, "OBR1");
    bytes[4] = 1;
    bytes[6] = 100;
    qToLittleEndian(ms, bytes.data() + 8);
    qToLittleEndian(index, bytes.data() + 12);
    char *p = bytes.data() + 16;
    auto real = [&](int i, float f) {
        quint32 bits;
        std::memcpy(&bits, &f, 4);
        qToLittleEndian(bits, p + i);
    };
    qToLittleEndian<quint32>(123, p);
    qToLittleEndian<quint32>(124, p + 4);
    qToLittleEndian<quint16>(64, p + 8);
    qToLittleEndian<quint32>(4294967294U, p + 10);
    qToLittleEndian<qint32>(-501234567, p + 14);
    qToLittleEndian<qint32>(-1799876543, p + 18);
    for (int i = 22; i <= 38; i += 4) real(i, i + .5f);
    for (int i = 42; i <= 50; i += 2) qToLittleEndian<quint16>(1000 + i, p + i);
    for (int i = 52; i <= 59; ++i) p[i] = char(i + 128);
    real(60, 355.25f);
    real(64, -4.5f);
    real(68, 250.f);
    real(72, 1.5f);
    real(76, std::numeric_limits<float>::infinity());
    real(80, std::numeric_limits<float>::quiet_NaN());
    qToLittleEndian<quint32>(70000, p + 84);
    qToLittleEndian<quint32>(20261220, p + 88);
    qToLittleEndian<quint32>(86399999, p + 92);
    p[96] = 12; p[97] = 2; p[98] = 4; p[99] = char(255);
    checksum(bytes);
    return bytes;
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
void writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(bytes), bytes.size());
    QVERIFY(file.flush());
}
} // namespace

class BoatLogStoreTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCOMPARE(AutopilotWire::crc32("123456789"), 0xcbf43926U);
    }

    void resumeAndSeparateMedia() {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        BoatLogStore store(folder.path());
        QVERIFY(!store.openLast());
        QVERIFY(!store.open(0));
        QVERIFY(!store.append(1, 0, record(1)));
        QVERIFY(store.open(0xabcdeffedcba0001ULL));
        QCOMPARE(QDir(store.directory()).dirName(), QString("ABCDEFFEDCBA0001"));
        QCOMPARE(store.fileId(), 1U);
        QCOMPARE(store.offset(), 0U);
        QVERIFY(!store.hasLogs());
        QVERIFY(!store.exportCsv(QUrl::fromLocalFile(folder.filePath("empty.csv"))));
        QVERIFY(store.append(1, 0, record(1)));
        QVERIFY(store.append(1, 0, record(1))); // lost ACK
        QVERIFY(store.append(1, 0, record(1) + record(2)));
        QCOMPARE(store.offset(), 240U);
        QVERIFY(!store.append(1, 0, record(1, 81)));
        QVERIFY(!store.append(2, 120, record(2)));
        QVERIFY(store.append(10, 0, record(1, 46)));
        QVERIFY(!store.append(1, 240, record(3)));
        QCOMPARE(store.fileId(), 10U);
        QCOMPARE(store.offset(), 120U);
        const QDir first(store.directory());
        QVERIFY(store.open(1));
        QVERIFY(!store.hasLogs());
        QCOMPARE(store.offset(), 0U);
        BoatLogStore offline(folder.path());
        QVERIFY(offline.openLast()); // an empty card doesn't displace saved logs
        QCOMPARE(offline.directory(), first.absolutePath());
        QCOMPARE(offline.fileId(), 10U);
        QCOMPARE(offline.offset(), 120U);
        QVERIFY(store.append(1, 0, record(1, 900)));
        QVERIFY(offline.openLast());
        QCOMPARE(offline.directory(), store.directory());
        QCOMPARE(readFile(first.filePath("00000001.OBP")), record(1) + record(2));
        QCOMPARE(readFile(first.filePath("0000000A.OBP")), record(1, 46));
    }

    void rejectInvalidBatches() {
        QTemporaryDir folder;
        BoatLogStore store(folder.path());
        QVERIFY(store.open(42));
        QVERIFY(!store.append(0, 0, record(1)));
        QVERIFY(!store.append(1, 0, {}));
        QVERIFY(!store.append(1, 0, record(1).first(119)));
        QVERIFY(!store.append(1, 120, record(2)));
        for (int field : {0, 4, 5, 6, 7, 12, 32, 116}) {
            auto bad = record(2);
            bad[field] ^= 1;
            if (field < 16) checksum(bad); // valid CRC, invalid fields
            QVERIFY(!store.append(1, 0, record(1) + bad));
            QVERIFY(!store.errorString().isEmpty());
            QCOMPARE(store.offset(), 0U);
            QVERIFY(!store.hasLogs());
        }
        QVERIFY(store.append(1, 0, record(1)));
        QVERIFY(!store.append(1, 1, record(1)));
        QVERIFY(!store.append(1, 120, record(3)));
        QCOMPARE(store.offset(), 120U);
    }

    void repairTornOrCorruptTail() {
        for (int length : {27, 120, 240}) {
            QTemporaryDir folder;
            BoatLogStore store(folder.path());
            QVERIFY(store.open(77));
            QVERIFY(store.append(1, 0, record(1)));
            const QDir dir(store.directory());
            const auto path = dir.filePath("00000001.OBP");
            QByteArray bad = record(2) + record(3);
            bad[11] ^= 1;
            const auto original = record(1) + bad.first(length);
            writeFile(path, original);
            BoatLogStore next(folder.path());
            QVERIFY(next.openLast());
            QCOMPARE(next.offset(), 120U);
            QCOMPARE(readFile(path), original);
            QVERIFY(next.append(1, 120, record(2)));
            QCOMPARE(next.offset(), 240U);
            QCOMPARE(readFile(path), record(1) + record(2));
            const auto preserved = dir.entryList({"*.damaged"}, QDir::Files);
            QCOMPARE(preserved.size(), 1);
            QCOMPARE(readFile(dir.filePath(preserved.first())), original);
        }
    }

    void csvAndSnapshot() {
        QTemporaryDir folder;
        BoatLogStore store(folder.path());
        QVERIFY(store.open(0x1f));
        QVERIFY(store.append(2, 0, record(1)));
        auto snapshot = store;
        QVERIFY(store.append(2, 120, record(2)));
        QVERIFY(store.append(0xfffffffeU, 0, record(1, 77)));
        const auto path = folder.filePath("журнал лодки.csv");
        const auto url = QUrl::fromLocalFile(path);
        QVERIFY(snapshot.exportCsv(url));
        QCOMPARE(readFile(path).count('\n'), 2);
        QVERIFY(store.exportCsv(url));
        auto rows = readFile(path).split('\n');
        QCOMPARE(rows.size(), 5);
        QCOMPARE(rows[0].split(',').size(), 41);
        QCOMPARE(rows[1], QByteArray("000000000000001F,2,1,23,123,124,64,4294967294,-50.1234567,-179.9876543,"
            "22.5,26.5,30.5,34.5,38.5,1042,1044,1046,1048,1050,180,181,182,183,184,185,186,187,"
            "355.25,-4.5,250,1.5,,,70000,20261220,86399999,12,2,4,255"));
        QVERIFY(rows[2].startsWith("000000000000001F,2,2,23,"));
        QVERIFY(rows[3].startsWith("000000000000001F,4294967294,1,77,"));
        const auto raw = QDir(store.directory()).filePath("00000002.OBP");
        QVERIFY(!store.exportCsv(QUrl::fromLocalFile(raw)));
        QCOMPARE(readFile(raw), record(1) + record(2));
        QVERIFY(!store.exportCsv(QUrl("https://example.invalid")));
        const auto good = readFile(path);
        auto damaged = record(1) + record(2);
        damaged[145] ^= 1;
        writeFile(raw, damaged);
        QVERIFY(!store.exportCsv(url));
        QCOMPARE(readFile(path), good); // atomic local export
    }

    void earlierSegmentRepairAndExternalWrite() {
        QTemporaryDir folder;
        BoatLogStore store(folder.path());
        QVERIFY(store.open(2));
        QVERIFY(store.append(1, 0, record(1) + record(2) + record(3)));
        QVERIFY(store.append(5, 0, record(1, 77)));
        const QDir dir(store.directory());
        const auto first = dir.filePath("00000001.OBP");
        auto damaged = readFile(first);
        damaged[156] ^= 1;
        writeFile(first, damaged);
        QVERIFY(store.openLast());
        QCOMPARE(store.fileId(), 1U);
        QCOMPARE(store.offset(), 120U);
        QVERIFY(store.append(1, 120, record(2)));
        QVERIFY(store.openLast()); // interrupted recovery before the old EOF
        QCOMPARE(store.fileId(), 1U);
        QCOMPARE(store.offset(), 240U);
        QVERIFY(store.append(1, 240, record(3)));
        QVERIFY(!store.append(5, 0, record(1, 25)));
        QVERIFY(store.append(5, 0, record(1, 77)));
        QVERIFY(store.openLast());
        QCOMPARE(store.fileId(), 5U);
        const auto path = dir.filePath("00000005.OBP");
        writeFile(path, record(1, 77) + record(2, 90));
        QVERIFY(!store.append(5, 120, record(2, 66)));
        QCOMPARE(readFile(path), record(1, 77) + record(2, 90));
        QVERIFY(!store.exportCsv(QUrl::fromLocalFile(folder.filePath("last-media"))));
        QVERIFY(store.openLast());
        QCOMPARE(store.offset(), 240U);
    }

    void multipleBatches() {
        QTemporaryDir folder;
        BoatLogStore store(folder.path());
        QVERIFY(store.open(123));
        QByteArray records;
        for (quint32 i = 1; i <= 701; ++i) records += record(i);
        QVERIFY(store.append(1, 0, records));
        QVERIFY(store.openLast());
        QCOMPARE(store.offset(), 701U * 120);
        const auto csv = folder.filePath("long.csv");
        QVERIFY(store.exportCsv(QUrl::fromLocalFile(csv)));
        QCOMPARE(readFile(csv).count('\n'), 702);
    }
};
QTEST_GUILESS_MAIN(BoatLogStoreTest)
#include "boat_log_store_test.moc"
