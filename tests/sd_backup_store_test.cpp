#include "sd_backup_store.h"
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

namespace {
constexpr quint64 card = 0xabcdef0123456789ULL;
const QString trip = "OBP/0000000A.BBX";
const QString logs = "OBP/0000000A.OBP";
const QString meta = "OBP/MEDIA.ID";

quint32 check(const QByteArray &bytes) {
    quint32 c = 0xffffffffU;
    for (unsigned char b : bytes) {
        c ^= b;
        for (int i = 0; i < 8; ++i) c = (c >> 1) ^ ((c & 1) ? 0x82f63b78U : 0U);
    }
    return ~c;
}

QByteArray readFile(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void writeFile(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(bytes), bytes.size());
}

// Independent reader checks the central directory, CRCs and exact bytes.
void checkZip(const QString &path, const QByteArray &expression) {
    QProcess reader;
    const QByteArray script = "from zipfile import ZipFile\nimport sys\n"
        "with ZipFile(sys.argv[1]) as z:\n"
        " assert z.testzip() is None\n"
        " assert len(set(z.namelist())) == len(z.namelist())\n"
        " assert {n:z.read(n) for n in z.namelist()} == " + expression;
    reader.start("python3", {"-c", QString::fromUtf8(script), path});
    QVERIFY(reader.waitForFinished());
    QVERIFY2(reader.exitStatus() == QProcess::NormalExit && reader.exitCode() == 0,
             reader.readAllStandardError().constData());
}

void add(SdBackupStore &store, const QString &name, const QByteArray &bytes) {
    QVERIFY(store.select(name, quint32(bytes.size())));
    const auto at = store.offset();
    QVERIFY(store.append(at, bytes.mid(at), check(bytes)));
    QVERIFY(store.complete());
}
} // namespace

class SdBackupStoreTest : public QObject {
    Q_OBJECT
private slots:
    void resumeAndOfflineZip() {
        QCOMPARE(check("123456789"), 0xe3069283U);
        QTemporaryDir tmp;
        const QString root = tmp.filePath("data");
        const auto zip = QUrl::fromLocalFile(tmp.filePath("рыбалка.zip"));
        {
            SdBackupStore first(root);
            QVERIFY(!first.openLast());
            QVERIFY(!first.begin(0));
            QVERIFY(!first.exportZip(zip));
            QVERIFY(first.begin(card));
            add(first, meta, "OBM1");
            QVERIFY(first.select(trip, 9));
            QVERIFY(!first.append(1, "1234", check("1234")));
            QVERIFY(first.append(0, "1234", check("1234")));
            QVERIFY(!first.finish());
        }
        SdBackupStore next(root);
        QVERIFY(!next.openLast());
        QVERIFY(next.begin(card));
        QVERIFY(next.select(trip, 9));
        QCOMPARE(next.offset(), 4U);
        QVERIFY(!next.select(logs, 0));
        QVERIFY(!next.append(4, {}, check("1234")));
        QVERIFY(!next.append(4, "567890", check("1234567890")));
        QVERIFY(next.append(4, "56789", 0xe3069283U));
        QVERIFY(!next.select(trip, 9));
        QVERIFY(next.select(meta, 4));
        QCOMPARE(next.offset(), 4U);
        QVERIFY(!next.complete());
        QVERIFY(next.append(4, {}, check("OBM1")));
        add(next, logs, {}); // preserve an empty file left by a power failure
        QVERIFY(next.finish());
        QVERIFY(!next.finish());
        SdBackupStore offline(root);
        QVERIFY(offline.openLast());
        QVERIFY(offline.available());
        QVERIFY(offline.exportZip(zip));
        checkZip(zip.toLocalFile(),
            "{'OBP/0000000A.BBX':b'123456789','OBP/0000000A.OBP':b'','OBP/MEDIA.ID':b'OBM1'}");
    }

    void preservePreviousAcrossCrcMismatchAndCancellation() {
        QTemporaryDir tmp;
        const QString root = tmp.filePath("store");
        const auto zip = QUrl::fromLocalFile(tmp.filePath("file.zip"));
        SdBackupStore store(root);
        QVERIFY(store.begin(card));
        add(store, trip, "old");
        add(store, logs, "abc");
        QVERIFY(store.finish());
        QVERIFY(store.begin(card));
        QVERIFY(store.select(trip, 3));
        QCOMPARE(store.offset(), 3U);
        QVERIFY(!store.append(3, {}, check("new")));
        QVERIFY(store.restartRequired());
        QCOMPARE(store.offset(), 0U);
        QVERIFY(store.append(0, "ne", check("ne")));
        QVERIFY(!store.restartRequired());
        QVERIFY(!store.finish());
        SdBackupStore next(root);
        QVERIFY(next.openLast());
        QVERIFY(next.exportZip(zip));
        checkZip(zip.toLocalFile(), "{'OBP/0000000A.BBX':b'old','OBP/0000000A.OBP':b'abc'}");
        QVERIFY(next.begin(card));
        QVERIFY(next.select(trip, 3));
        QCOMPARE(next.offset(), 2U);
        QVERIFY(next.append(2, "w", check("new")));
        QVERIFY(next.finish());
        QVERIFY(next.exportZip(zip));
        checkZip(zip.toLocalFile(), "{'OBP/0000000A.BBX':b'new'}");
        QVERIFY(next.begin(card + 1));
        QVERIFY(next.select(trip, 3));
        QCOMPARE(next.offset(), 0U);
        QVERIFY(!next.append(0, "abc", 1));
        QVERIFY(!next.restartRequired());
        QVERIFY(next.append(0, "abc", check("abc")));
        QVERIFY(next.finish());
        QVERIFY(next.exportZip(zip));
        checkZip(zip.toLocalFile(), "{'OBP/0000000A.BBX':b'abc'}");
        QVERIFY(next.begin(card));
        QVERIFY(next.finish());
        QVERIFY(next.openLast());
        QVERIFY(next.exportZip(zip));
        checkZip(zip.toLocalFile(), "{}");
    }

    void namesAndSymlinks() {
        QTemporaryDir tmp;
        const QString root = tmp.filePath("store");
        const auto other = tmp.filePath("other");
        writeFile(other, "safe");
        SdBackupStore s(root);
        QVERIFY(s.begin(card));
        for (const auto bad : {"", "/", "OBP/", "OBP/00000000.OBP", "OBP/0000000a.BBX",
                               "OBP/00000001.BBX\n", "OBP/00000001.BBX.part", "../MEDIA.ID",
                               "/OBP/MEDIA.ID", "OBP/../MEDIA.ID", "OBP\\MEDIA.ID", "OBP/MEDIA.ID/."})
            QVERIFY(!s.select(bad, 4));
        QVERIFY(s.select(trip, 4));
        QVERIFY(s.append(0, "sa", check("sa")));
        QDir media(QDir(root).filePath("ABCDEF0123456789"));
        const auto parts = media.entryList({"*.part"}, QDir::Files);
        QCOMPARE(parts.size(), 1);
        const auto part = media.filePath(parts.first());
        QVERIFY(QFile::remove(part));
        QVERIFY(QFile::link(other, part));
        QVERIFY(!s.append(2, "fe", check("safe")));
        QVERIFY(s.begin(card));
        QVERIFY(!s.select(trip, 4));
        QCOMPARE(readFile(other), "safe");
        QVERIFY(QFile::remove(part));
        add(s, meta, "test");
        QVERIFY(s.finish());
        QVERIFY(!s.exportZip(QUrl("https://example.invalid/backup.zip")));
        QVERIFY(!s.exportZip(QUrl::fromLocalFile(media.filePath("backup.zip"))));
        QVERIFY(!s.exportZip(QUrl::fromLocalFile(QDir(root).filePath("last.json"))));
        QVERIFY(QFile::link(other, tmp.filePath("link.zip")));
        QVERIFY(!s.exportZip(QUrl::fromLocalFile(tmp.filePath("link.zip"))));
        QCOMPARE(readFile(other), "safe");
        writeFile(QDir(root).filePath("last.json"),
                  R"({"version":1,"media":"ABCDEF0123456789","files":[["../other",4,0,0]]})");
        QVERIFY(!s.openLast());
    }

    void localDamageAndAtomicExport() {
        QTemporaryDir tmp;
        const auto root = tmp.filePath("data");
        const auto zip = QUrl::fromLocalFile(tmp.filePath("copy.zip"));
        SdBackupStore store(root);
        const QByteArray bytes(160001, char(255));
        QVERIFY(store.begin(card));
        add(store, trip, bytes);
        QVERIFY(store.finish());
        QVERIFY(store.exportZip(zip));
        checkZip(zip.toLocalFile(), "{'OBP/0000000A.BBX':bytes([255])*160001}");
        const auto original = readFile(zip.toLocalFile());
        const QDir folder(QDir(root).filePath("ABCDEF0123456789"));
        const auto blobs = folder.entryList({"*.raw"}, QDir::Files);
        QCOMPARE(blobs.size(), 1);
        const auto blob = folder.filePath(blobs.first());
        writeFile(blob, QByteArray(bytes.size(), 'X'));
        QVERIFY(!store.exportZip(zip));
        QCOMPARE(readFile(zip.toLocalFile()), original);
        QVERIFY(store.begin(card));
        QVERIFY(store.select(trip, quint32(bytes.size())));
        QVERIFY(!store.append(store.offset(), {}, check(bytes)));
        QVERIFY(store.restartRequired());
        QVERIFY(store.append(0, bytes, check(bytes)));
        QVERIFY(store.finish());
        QVERIFY(store.exportZip(zip));
        QCOMPARE(readFile(zip.toLocalFile()), original);
    }
};

QTEST_GUILESS_MAIN(SdBackupStoreTest)
#include "sd_backup_store_test.moc"
