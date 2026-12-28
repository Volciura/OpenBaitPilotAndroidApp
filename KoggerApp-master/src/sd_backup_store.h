#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QUrl>

class QIODevice;

// Value type for one serialized download worker. Only finish() publishes a set.
// Neither cancel nor a partial transfer replaces the last offline backup.
class SdBackupStore {
public:
    explicit SdBackupStore(QString root = {});
    bool openLast();
    bool begin(quint64 media);
    bool select(const QString &relativeName, quint32 size);
    quint32 offset() const { return offset_; }
    // CRC32C of [0, offset + bytes.size()). Even an existing full prefix must
    // receive a matching EOF response before the file counts as complete.
    bool append(quint32 offset, const QByteArray &bytes, quint32 crcPrefix);
    bool complete() const { return complete_; }
    bool restartRequired() const { return restart_; }
    bool finish();
    bool exportZip(const QUrl &destination);
    bool available() const { return !lastDir_.isEmpty(); }
    QString errorString() const { return error_; }

private:
    struct Entry {
        quint32 size = 0, crc = 0, zipCrc = 0;
        bool staged = false;
    };
    using Files = QMap<QString, Entry>;
    bool fail(const QString &message);
    static QString blob(const QString &dir, const QString &name, const Entry &entry);
    bool writeZip(QIODevice &out) const;
    Files last_, pending_;
    QString root_, lastDir_, dir_, name_, input_, error_;
    Entry current_;
    quint32 offset_ = 0;
    bool complete_ = false, restart_ = false;
};
