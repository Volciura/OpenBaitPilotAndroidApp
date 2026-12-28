#include "boat_log_store.h"
#include "autopilot_wire.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUuid>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <limits>

namespace {
constexpr quint32 recordSize = 120;
constexpr quint32 batchSize = 256 * recordSize;
constexpr char csvHeader[] =
    "media_id_hex,file_id,record_no,stm_rx_ms,trace_seq,latest_trace_seq,trace_count,trace_ms,"
    "latitude_deg,longitude_deg,speed_mps,heading_deg,desired_deg,cross_track_m,distance_m,"
    "motor_us,rudder_us,hopper_us,gps_age_ms,imu_age_ms,mode,rc_ok,gps_ok,mission_state,"
    "mission_reason,failsafe_flags,power_flags,orientation_ok,corrected_heading_deg,yaw_rate_dps,"
    "course_deg,hdop,voltage_v,current_a,gps_fix_age_ms,gps_date_yyyymmdd,gps_utc_ms_of_day,"
    "satellites,load,trip_type,target_point\n";

QString hexId(quint64 id, int width) {
    return QString::number(id, 16).toUpper().rightJustified(width, '0');
}

bool writeMarker(const QString &path, const QByteArray &value) {
    QSaveFile marker(path);
    return marker.open(QIODevice::WriteOnly) && marker.write(value) == value.size() && marker.commit();
}

bool validRecord(const char *record, quint32 number) {
    return std::memcmp(record, "OBR1", 4) == 0 && record[4] == 1 && !record[5]
        && qFromLittleEndian<quint16>(record + 6) == 100
        && qFromLittleEndian<quint32>(record + 12) == number
        && qFromLittleEndian<quint32>(record + 116)
            == AutopilotWire::crc32(QByteArray::fromRawData(record, 116));
}

void csvRow(QByteArray &rows, const QByteArray &prefix, const char *record) {
    const char *payload = record + 16;
    auto number = [&](quint32 value) { rows += ','; rows += QByteArray::number(value); };
    auto real = [&](int offset) {
        const quint32 bits = qFromLittleEndian<quint32>(payload + offset);
        float value;
        static_assert(sizeof(value) == sizeof(bits));
        std::memcpy(&value, &bits, sizeof(value));
        rows += ',';
        if (std::isfinite(value))
            rows += QByteArray::number(value, 'g', std::numeric_limits<float>::max_digits10);
    };
    rows += prefix;
    number(qFromLittleEndian<quint32>(record + 12));
    number(qFromLittleEndian<quint32>(record + 8));
    number(qFromLittleEndian<quint32>(payload));
    number(qFromLittleEndian<quint32>(payload + 4));
    number(qFromLittleEndian<quint16>(payload + 8));
    number(qFromLittleEndian<quint32>(payload + 10));
    for (int at : {14, 18}) {
        rows += ',';
        rows += QByteArray::number(qFromLittleEndian<qint32>(payload + at) / 1e7, 'f', 7);
    }
    for (int at = 22; at <= 38; at += 4) real(at);
    for (int at = 42; at <= 50; at += 2) number(qFromLittleEndian<quint16>(payload + at));
    for (int at = 52; at <= 59; ++at) number(quint8(payload[at]));
    for (int at = 60; at <= 80; at += 4) real(at);
    for (int at = 84; at <= 92; at += 4) number(qFromLittleEndian<quint32>(payload + at));
    for (int at = 96; at <= 99; ++at) number(quint8(payload[at]));
    rows += '\n';
}

// Stop at the first unverified byte. Never skip a corrupt record and then
// concatenate a later record as though its offset belonged to the prefix.
bool scan(QFile &file, quint32 limit, quint32 &verified, QIODevice *csv = nullptr,
          const QByteArray &prefix = {}) {
    verified = 0;
    while (limit - verified >= recordSize) {
        const quint32 n = qMin(batchSize, (limit - verified) / recordSize * recordSize);
        const QByteArray block = file.read(n);
        if (block.size() != n) return false;
        QByteArray rows;
        for (quint32 i = 0; i < n; i += recordSize) {
            const char *record = block.constData() + i;
            if (!validRecord(record, verified / recordSize + 1)) return !csv;
            if (csv) csvRow(rows, prefix, record);
            verified += recordSize;
        }
        if (csv && csv->write(rows) != rows.size()) return false;
    }
    return true;
}
} // namespace

BoatLogStore::BoatLogStore(QString root) {
    if (root.isEmpty()) {
        const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (!base.isEmpty()) root = QDir(base).filePath("BoatLogs");
    }
    if (!root.isEmpty()) root_ = QDir(root).absolutePath();
}

bool BoatLogStore::fail(const QString &message) {
    error_ = message;
    return false;
}

QString BoatLogStore::segment(quint32 id) const {
    return QDir(directory_).filePath(hexId(id, 8) + ".OBP");
}

bool BoatLogStore::remember() {
    const QByteArray name = QDir(directory_).dirName().toLatin1();
    return writeMarker(QDir(root_).filePath("last-media"), name)
        || fail(QStringLiteral("Не удалось запомнить карту памяти."));
}

bool BoatLogStore::openLast() {
    QFile marker(QDir(root_).filePath("last-media"));
    if (root_.isEmpty() || !marker.open(QIODevice::ReadOnly) || marker.size() != 16)
        return fail(QStringLiteral("Нет сохранённых журналов."));
    const QByteArray text = marker.read(16);
    const quint64 id = text.toULongLong(nullptr, 16);
    if (!id || text != hexId(id, 16).toLatin1())
        return fail(QStringLiteral("Не удалось определить последнюю карту памяти."));
    return open(id) && (hasLogs_ || fail(QStringLiteral("Нет сохранённых журналов.")));
}

bool BoatLogStore::open(quint64 mediaId) {
    *this = BoatLogStore(root_);
    if (!mediaId || root_.isEmpty()) return fail(QStringLiteral("Недоступен архив журналов."));
    const QString path = QDir(root_).filePath(hexId(mediaId, 16));
    if (QFileInfo(path).isSymLink() || !QDir().mkpath(path))
        return fail(QStringLiteral("Не удалось создать каталог журналов."));
    const QDir folder(path);
    QMap<quint32, quint32> sizes, damaged;
    const auto entries = folder.entryInfoList({"*.OBP"}, QDir::Files, QDir::Name);
    for (const auto &entry : entries) {
        const quint32 id = entry.completeBaseName().toUInt(nullptr, 16);
        if (!id || entry.fileName() != hexId(id, 8) + ".OBP") continue;
        QFile source(entry.absoluteFilePath());
        quint32 valid = 0;
        if (entry.isSymLink() || entry.size() > UINT32_MAX || !source.open(QIODevice::ReadOnly)
            || !scan(source, quint32(entry.size()), valid))
            return fail(QStringLiteral("Ошибка чтения журнала %1.").arg(entry.fileName()));
        sizes.insert(id, valid);
        if (valid != entry.size()) damaged.insert(id, quint32(entry.size()));
    }
    directory_ = path;
    lengths_ = sizes;
    damagedSizes_ = damaged;
    fileId_ = !damaged.isEmpty() ? damaged.firstKey() : sizes.isEmpty() ? 1U : sizes.lastKey();
    // If an earlier segment was being repaired, its new prefix may be
    // valid but shorter than the file on the card. Resume there first.
    QFile cursor(folder.filePath("repair-id"));
    if (cursor.open(QIODevice::ReadOnly) && cursor.size() == 8) {
        const quint32 resume = cursor.read(8).toUInt(nullptr, 16);
        if (sizes.contains(resume)) fileId_ = qMin(fileId_, resume);
    }
    for (quint32 length : sizes) hasLogs_ |= length > 0;
    return !hasLogs_ || remember();
}

bool BoatLogStore::append(quint32 id, quint32 at, const QByteArray &records) {
    error_.clear();
    if (!fileId_ || id < fileId_ || (id != fileId_ && at != 0)
        || at > lengths_.value(id) || at % recordSize || records.isEmpty()
        || records.size() % recordSize || quint64(records.size()) > UINT32_MAX - at)
        return fail(QStringLiteral("Неверный номер или смещение блока журнала."));
    for (quint32 i = 0; i < records.size(); i += recordSize)
        if (!validRecord(records.constData() + i, (at + i) / recordSize + 1))
            return fail(QStringLiteral("Повреждена запись журнала."));

    const quint32 known = lengths_.value(id);
    const quint32 overlap = qMin(known - at, quint32(records.size()));
    QFile file(segment(id));
    const QIODevice::OpenMode mode = lengths_.contains(id) ? QIODevice::ExistingOnly : QIODevice::NewOnly;
    if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadWrite | mode)
        || file.size() != damagedSizes_.value(id, known))
        return fail(QStringLiteral("Локальный журнал изменён или недоступен. Откройте архив заново."));
    if (overlap && (!file.seek(at) || file.read(overlap) != records.first(overlap)))
        return fail(QStringLiteral("Блок отличается от ранее сохранённых данных."));

    const QString cursor = QDir(directory_).filePath("repair-id");
    const bool older = !lengths_.isEmpty() && id < lengths_.lastKey();
    if (older && (damagedSizes_.contains(id) || id != fileId_)
        && !writeMarker(cursor, hexId(id, 8).toLatin1()))
        return fail(QStringLiteral("Не удалось запомнить номер восстанавливаемого журнала."));

    if (overlap < records.size()) {
        // Preserve the entire old file before replacing an incomplete tail.
        // Reading/exporting an archive alone never modifies its segments.
        if (damagedSizes_.contains(id)) {
            const QString backup = file.fileName() + "." + QUuid::createUuid().toString(QUuid::Id128) + ".damaged";
            if (!QFile::copy(file.fileName(), backup) || !file.resize(known))
                return fail(QStringLiteral("Не удалось восстановить неполный журнал."));
            damagedSizes_.remove(id);
        }
        const qint64 count = records.size() - overlap;
        if (!file.seek(known) || file.write(records.constData() + overlap, count) != count || !file.flush())
            return fail(QStringLiteral("Ошибка записи журнала. Проверьте свободное место."));
        lengths_.insert(id, at + quint32(records.size()));
    }
    if (!older && id != fileId_ && QFile::exists(cursor) && !QFile::remove(cursor))
        return fail(QStringLiteral("Не удалось завершить восстановление журнала."));
    fileId_ = id;
    if (!hasLogs_) {
        hasLogs_ = true;
        return remember();
    }
    return true;
}

bool BoatLogStore::exportCsv(const QUrl &destination) {
    error_.clear();
    if (!hasLogs_) return fail(QStringLiteral("Нет данных для экспорта."));
    const QByteArray media = QDir(directory_).dirName().toLatin1() + ',';
    auto writeCsv = [&](QIODevice &out) {
        if (out.write(csvHeader) != qint64(sizeof(csvHeader) - 1)) return false;
        for (auto it = lengths_.cbegin(); it != lengths_.cend(); ++it) {
            if (!it.value()) continue;
            QFile file(segment(it.key()));
            quint32 valid = 0;
            if (!file.open(QIODevice::ReadOnly)
                || !scan(file, it.value(), valid, &out, media + QByteArray::number(it.key()))
                || valid != it.value()) return false;
        }
        return true;
    };
#ifdef Q_OS_ANDROID
    if (destination.scheme() == "content" && !destination.authority().isEmpty()) {
        // Android document providers do not generally support a sibling
        // temporary file and atomic rename. Verify before opening the URI.
        QTemporaryFile staged;
        if (!staged.open() || !writeCsv(staged) || !staged.flush() || !staged.seek(0))
            return fail(QStringLiteral("Не удалось подготовить CSV."));
        QFile out(destination.toString(QUrl::FullyEncoded));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(out.errorString());
        while (!staged.atEnd()) {
            const auto chunk = staged.read(65536);
            if (chunk.isEmpty() || out.write(chunk) != chunk.size())
                return fail(QStringLiteral("Не удалось записать CSV в выбранный документ."));
        }
        return out.flush() || fail(out.errorString());
    }
#endif
    if (!destination.isLocalFile() || destination.toLocalFile().isEmpty())
        return fail(QStringLiteral("Выберите файл CSV."));
    const QFileInfo target(destination.toLocalFile());
    const bool archiveFolder = target.canonicalPath() == QDir(directory_).canonicalPath()
        || target.canonicalPath() == QDir(root_).canonicalPath();
    if (target.suffix().compare("OBP", Qt::CaseInsensitive) == 0 || target.isSymLink()
        || (archiveFolder && target.suffix().compare("csv", Qt::CaseInsensitive) != 0))
        return fail(QStringLiteral("Выберите файл вне служебных данных архива."));
    QSaveFile output(target.absoluteFilePath());
    return (output.open(QIODevice::WriteOnly) && writeCsv(output) && output.commit())
        || fail(QStringLiteral("Не удалось сохранить CSV. Проверьте журнал и свободное место."));
}
