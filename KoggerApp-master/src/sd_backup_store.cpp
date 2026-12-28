#include "sd_backup_store.h"
#include "autopilot_wire.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <array>

namespace {
// SD replies use Castagnoli, while ZIP requires IEEE. The two polynomials
// matter here: a file may already contain its own per-record IEEE checksums.
template<quint32 polynomial>
quint32 updateCrc(quint32 previous, const QByteArray &block) {
    static constexpr auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < t.size(); ++i) {
            quint32 c = i;
            for (int j = 0; j < 8; ++j) c = (c >> 1) ^ ((c & 1) ? polynomial : 0U);
            t[i] = c;
        }
        return t;
    }();
    quint32 c = ~previous;
    for (unsigned char b : block) c = table[(c ^ b) & 255] ^ (c >> 8);
    return ~c;
}
constexpr auto crc32c = updateCrc<0x82f63b78U>;
constexpr auto zipCrc = updateCrc<0xedb88320U>;

bool validName(const QString &name) {
    static const QRegularExpression allowed(
        QStringLiteral(R"(\AOBP/(?:MEDIA\.ID|(?!00000000)[0-9A-F]{8}\.(?:BBX|OBP))\z)"));
    return allowed.match(name).hasMatch();
}

QString mediaName(quint64 media) {
    return QString::number(media, 16).toUpper().rightJustified(16, '0');
}

bool safeDir(const QString &path) {
    const QFileInfo dir(path);
    return !path.isEmpty() && !dir.isSymLink() && dir.isDir();
}

bool regular(const QString &path, quint32 size) {
    const QFileInfo info(path);
    return !info.isSymLink() && info.isFile() && info.size() == size;
}

// Bounded memory for both resumption and export. Re-check the on-disk bytes
// before committing any manifest or ZIP, independently of the transfer state.
bool streamFile(const QString &path, quint32 size, quint32 &crc, quint32 &zip, QIODevice *out = nullptr) {
    QFile file(path);
    if (!regular(path, size) || !file.open(QIODevice::ReadOnly)) return false;
    crc = zip = 0;
    for (quint32 left = size; left;) {
        const auto count = qMin(left, 65536U);
        const QByteArray bytes = file.read(count);
        if (bytes.size() != count || (out && out->write(bytes) != count)) return false;
        crc = crc32c(crc, bytes);
        zip = zipCrc(zip, bytes);
        left -= count;
    }
    return file.size() == size;
}

void put64(QByteArray &bytes, quint64 value) {
    AutopilotWire::put32(bytes, quint32(value));
    AutopilotWire::put32(bytes, quint32(value >> 32));
}
} // namespace

SdBackupStore::SdBackupStore(QString root) {
    if (root.isEmpty()) {
        const auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (!base.isEmpty()) root = QDir(base).filePath("SdBackups");
    }
    if (!root.isEmpty()) root_ = QDir(root).absolutePath();
}

bool SdBackupStore::fail(const QString &text) {
    error_ = text;
    return false;
}

// Only the basename of a strictly validated "OBP/..." entry reaches the disk.
// A partial download cannot alias a published, immutable blob.
QString SdBackupStore::blob(const QString &dir, const QString &name, const Entry &entry) {
    const QString key = name.mid(4) + "." + QString::number(entry.size);
    return QDir(dir).filePath(key + (entry.staged ? ".part" : "." + QString::number(entry.crc, 16) + ".raw"));
}

bool SdBackupStore::openLast() {
    *this = SdBackupStore(root_);
    QFile manifest(QDir(root_).filePath("last.json"));
    const QString invalid = QStringLiteral("Завершённая копия microSD недоступна.");
    if (!safeDir(root_) || QFileInfo(manifest).isSymLink() || !manifest.open(QIODevice::ReadOnly))
        return fail(invalid);
    const auto json = QJsonDocument::fromJson(manifest.readAll()).object();
    const auto id = json.value("media").toString();
    const auto files = json.value("files");
    const auto media = id.toULongLong(nullptr, 16);
    const auto dir = QDir(root_).filePath(id);
    if (!media || id != mediaName(media) || json.value("version").toInt() != 1
        || !files.isArray() || !safeDir(dir)) return fail(invalid);
    Files loaded;
    for (const auto &item : files.toArray()) {
        const auto fields = item.toArray();
        if (fields.size() != 4) return fail(invalid);
        const auto name = fields.at(0).toString();
        const auto size = fields.at(1).toInteger(-1);
        const auto crc = fields.at(2).toInteger(-1);
        const auto zip = fields.at(3).toInteger(-1);
        if (!validName(name) || loaded.contains(name)
            || size < 0 || size > UINT32_MAX || crc < 0 || crc > UINT32_MAX
            || zip < 0 || zip > UINT32_MAX) return fail(invalid);
        Entry entry{quint32(size), quint32(crc), quint32(zip)};
        if (!regular(blob(dir, name, entry), entry.size)) return fail(invalid);
        loaded.insert(name, entry);
    }
    last_ = std::move(loaded);
    lastDir_ = dir;
    return true;
}

bool SdBackupStore::begin(quint64 media) {
    if (!available()) openLast();
    error_.clear();
    dir_.clear();
    name_.clear();
    pending_.clear();
    complete_ = restart_ = false;
    offset_ = 0;
    const auto path = QDir(root_).filePath(mediaName(media));
    if (!media || root_.isEmpty() || !QDir().mkpath(root_) || !safeDir(root_)
        || !QDir().mkpath(path) || !safeDir(path))
        return fail(QStringLiteral("Не удалось открыть хранилище копий microSD."));
    dir_ = path;
    return true;
}

bool SdBackupStore::select(const QString &name, quint32 size) {
    error_.clear();
    if (!safeDir(root_) || !safeDir(dir_) || (!name_.isEmpty() && !complete_)
        || !validName(name) || pending_.contains(name))
        return fail(QStringLiteral("Недопустимый файл или повтор имени в списке microSD."));
    Entry next{size, 0, 0, true};
    QString path = blob(dir_, name, next);
    const QFileInfo info(path);
    quint32 at = 0;
    const auto previous = last_.constFind(name);
    if (info.isSymLink()) return fail(QStringLiteral("Копия содержит ссылку на другой файл."));
    if (info.exists()) {
        if (!info.isFile() || info.size() < 0 || info.size() > size)
            return fail(QStringLiteral("Недопустимый размер незавершённого файла."));
        at = quint32(info.size());
    } else if (dir_ == lastDir_ && previous != last_.cend() && previous->size == size) {
        next.staged = false;
        path = blob(dir_, name, previous.value());
        at = size;
    }
    if (at && !streamFile(path, at, next.crc, next.zipCrc))
        return fail(QStringLiteral("Не удалось проверить сохранённую часть %1.").arg(name));
    name_ = name;
    input_ = path;
    offset_ = at;
    current_ = next;
    complete_ = restart_ = false;
    return true;
}

bool SdBackupStore::append(quint32 at, const QByteArray &bytes, quint32 crcPrefix) {
    error_.clear();
    restart_ = false;
    if (name_.isEmpty() || complete_ || at != offset_ || bytes.size() > current_.size - at
        || (bytes.isEmpty() && at != current_.size) || !safeDir(root_) || !safeDir(dir_))
        return fail(QStringLiteral("Неверное смещение или размер блока microSD."));
    const auto checksum = crc32c(current_.crc, bytes);
    if (checksum != crcPrefix) {
        // The card has different bytes at the same path. A zero-length
        // working file persists that decision across a restart of the app.
        if (at) {
            current_ = Entry{current_.size, 0, 0, true};
            input_ = blob(dir_, name_, current_);
            QSaveFile reset(input_);
            if (QFileInfo(input_).isSymLink() || !reset.open(QIODevice::WriteOnly) || !reset.commit())
                return fail(QStringLiteral("Не удалось начать загрузку файла заново."));
            offset_ = 0;
            restart_ = true;
        }
        return fail(QStringLiteral("Контрольная сумма %1 не совпадает. Повторите загрузку.").arg(name_));
    }
    if (current_.staged) {
        QFile file(input_);
        const QFileInfo info(file);
        if (info.isSymLink() || (info.exists() && !info.isFile()) ||
            !file.open(QIODevice::ReadWrite | (info.exists() ? QIODevice::ExistingOnly : QIODevice::NewOnly))
            || file.size() != offset_ || !file.seek(offset_) || file.write(bytes) != bytes.size() || !file.flush())
            return fail(QStringLiteral("Не удалось записать %1. Проверьте свободное место.").arg(name_));
    }
    offset_ += quint32(bytes.size());
    current_.crc = checksum;
    current_.zipCrc = zipCrc(current_.zipCrc, bytes);
    complete_ = offset_ == current_.size;
    if (complete_) pending_.insert(name_, current_);
    return true;
}

bool SdBackupStore::finish() {
    error_.clear();
    if (!safeDir(root_) || !safeDir(dir_) || (!name_.isEmpty() && !complete_))
        return fail(QStringLiteral("Загрузка microSD ещё не завершена."));
    QJsonArray files;
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        const auto source = blob(dir_, it.key(), it.value());
        quint32 crc, zip;
        if (!streamFile(source, it->size, crc, zip) || crc != it->crc || zip != it->zipCrc)
            return fail(QStringLiteral("Изменился локальный файл %1.").arg(it.key()));
        if (it->staged) {
            Entry published = it.value();
            published.staged = false;
            const auto target = blob(dir_, it.key(), published);
            const QFileInfo info(target);
            if (info.isSymLink()) return fail(QStringLiteral("Недопустимая ссылка в хранилище."));
            if (info.exists()) {
                // A former snapshot may already have the same object. Repair
                // a damaged local copy only after verifying the new one.
                if (!streamFile(target, it->size, crc, zip) || crc != it->crc || zip != it->zipCrc) {
                    QSaveFile repair(target);
                    if (!repair.open(QIODevice::WriteOnly) || !streamFile(source, it->size, crc, zip, &repair)
                        || crc != it->crc || zip != it->zipCrc || !repair.commit())
                        return fail(QStringLiteral("Не удалось восстановить %1.").arg(it.key()));
                }
                QFile::remove(source);
            } else if (!QFile::rename(source, target)) {
                return fail(QStringLiteral("Не удалось сохранить %1.").arg(it.key()));
            }
            it->staged = false;
        }
        files.append(QJsonArray{it.key(), qint64(it->size), qint64(it->crc), qint64(it->zipCrc)});
    }
    const QJsonObject data{{"version", 1}, {"media", QDir(dir_).dirName()}, {"files", files}};
    const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
    QSaveFile marker(QDir(root_).filePath("last.json"));
    if (QFileInfo(marker.fileName()).isSymLink() || !marker.open(QIODevice::WriteOnly)
        || marker.write(bytes) != bytes.size() || !marker.commit())
        return fail(QStringLiteral("Не удалось опубликовать копию microSD. Проверьте свободное место."));
    last_ = pending_;
    lastDir_ = dir_;
    dir_.clear();
    return true;
}

// Write local headers, file data and a central directory without seeking.
// This also works for Android providers that expose a sequential document.
// ZIP64 is emitted only for fields that do not fit the classic representation.
bool SdBackupStore::writeZip(QIODevice &out) const {
    using namespace AutopilotWire;
    quint64 pos = 0;
    bool large = false;
    QVector<quint64> offsets;
    offsets.reserve(last_.size());
    auto write = [&](const QByteArray &bytes) {
        if (out.write(bytes) != bytes.size()) return false;
        pos += bytes.size();
        return true;
    };
    auto header = [&](const QByteArray &name, const Entry &e, quint64 offset, bool central) {
        const bool largeSize = e.size == UINT32_MAX;
        const bool largeOffset = offset >= UINT32_MAX;
        large |= largeSize || largeOffset;
        const quint16 version = largeSize || largeOffset ? 45 : 20;
        QByteArray b, extra;
        if (largeSize) { put64(extra, e.size); put64(extra, e.size); }
        if (central && largeOffset) put64(extra, offset);
        put32(b, central ? 0x02014b50 : 0x04034b50);
        if (central) put16(b, version);
        put16(b, version);
        put16(b, 0); put16(b, 0);       // ASCII names, store without compression
        put16(b, 0); put16(b, 0x21);    // no trustworthy FAT timestamp
        put32(b, e.zipCrc);
        put32(b, e.size); put32(b, e.size);
        put16(b, quint16(name.size()));
        put16(b, extra.isEmpty() ? 0 : quint16(extra.size() + 4));
        if (central) {
            put16(b, 0); put16(b, 0); put16(b, 0); put32(b, 0);
            put32(b, largeOffset ? UINT32_MAX : quint32(offset));
        }
        b += name;
        if (!extra.isEmpty()) { put16(b, 1); put16(b, quint16(extra.size())); b += extra; }
        return write(b);
    };
    for (auto it = last_.cbegin(); it != last_.cend(); ++it) {
        offsets.append(pos);
        quint32 crc, zip;
        if (!header(it.key().toLatin1(), it.value(), pos, false)
            || !streamFile(blob(lastDir_, it.key(), it.value()), it->size, crc, zip, &out)
            || crc != it->crc || zip != it->zipCrc) return false;
        pos += it->size;
    }
    const quint64 centralStart = pos, count = offsets.size();
    qsizetype i = 0;
    for (auto it = last_.cbegin(); it != last_.cend(); ++it)
        if (!header(it.key().toLatin1(), it.value(), offsets.at(i++), true)) return false;
    const quint64 centralSize = pos - centralStart;
    QByteArray end;
    if (large || count >= UINT16_MAX || centralStart >= UINT32_MAX || centralSize >= UINT32_MAX) {
        put32(end, 0x06064b50); put64(end, 44);
        put16(end, 45); put16(end, 45);
        put32(end, 0); put32(end, 0);
        put64(end, count); put64(end, count);
        put64(end, centralSize); put64(end, centralStart);
        put32(end, 0x07064b50); put32(end, 0); put64(end, pos); put32(end, 1);
    }
    put32(end, 0x06054b50); put16(end, 0); put16(end, 0);
    const auto shortCount = count >= UINT16_MAX ? quint16(UINT16_MAX) : quint16(count);
    put16(end, shortCount); put16(end, shortCount);
    put32(end, centralSize >= UINT32_MAX ? UINT32_MAX : quint32(centralSize));
    put32(end, centralStart >= UINT32_MAX ? UINT32_MAX : quint32(centralStart));
    put16(end, 0);
    return write(end);
}

bool SdBackupStore::exportZip(const QUrl &destination) {
    error_.clear();
    if (!available() || !safeDir(root_) || !safeDir(lastDir_))
        return fail(QStringLiteral("Нет завершённой копии microSD."));
#ifdef Q_OS_ANDROID
    if (destination.scheme() == "content" && !destination.authority().isEmpty()) {
        // Verify before truncating a provider document. Unlike a local path,
        // a content URI cannot be atomically replaced by QSaveFile.
        for (auto it = last_.cbegin(); it != last_.cend(); ++it) {
            quint32 crc, zip;
            if (!streamFile(blob(lastDir_, it.key(), it.value()), it->size, crc, zip)
                || crc != it->crc || zip != it->zipCrc)
                return fail(QStringLiteral("Повреждён файл %1. Повторите загрузку.").arg(it.key()));
        }
        QFile file(destination.toString(QUrl::FullyEncoded));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(file.errorString());
        if (!writeZip(file) || !file.flush())
            return fail(QStringLiteral("ZIP записан не полностью. Проверьте свободное место и повторите экспорт."));
        file.close();
        return file.error() == QFile::NoError || fail(file.errorString());
    }
#endif
    if (!destination.isLocalFile() || destination.toLocalFile().isEmpty())
        return fail(QStringLiteral("Выберите файл ZIP."));
    const QFileInfo target(destination.toLocalFile());
    const QString parent = target.dir().canonicalPath(), root = QDir(root_).canonicalPath();
    if (target.isSymLink() || parent.isEmpty() || root.isEmpty() || parent == root
        || parent.startsWith(root + "/") || target.suffix().compare("zip", Qt::CaseInsensitive))
        return fail(QStringLiteral("Выберите файл ZIP вне служебных данных приложения."));
    QSaveFile file(target.absoluteFilePath());
    return (file.open(QIODevice::WriteOnly) && writeZip(file) && file.commit())
        || fail(QStringLiteral("ZIP не сохранён. Проверьте копию microSD и свободное место."));
}
