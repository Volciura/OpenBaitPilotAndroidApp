#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QUrl>

// One writer per archive. A copy can export the verified prefix while
// downloads continue on the original object.
class BoatLogStore {
public:
    explicit BoatLogStore(QString root = {});
    bool open(quint64 mediaId);
    bool openLast();
    quint32 fileId() const { return fileId_; }
    quint32 offset() const { return lengths_.value(fileId_); }
    bool append(quint32 fileId, quint32 offset, const QByteArray &completeRecords);
    bool exportCsv(const QUrl &destination);
    QString errorString() const { return error_; }
    QString directory() const { return directory_; }
    bool hasLogs() const { return hasLogs_; }

private:
    bool fail(const QString &message);
    bool remember();
    QString segment(quint32 id) const;

    QString root_, directory_, error_;
    QMap<quint32, quint32> lengths_;
    QMap<quint32, quint32> damagedSizes_;
    quint32 fileId_ = 0;
    bool hasLogs_ = false;
};
