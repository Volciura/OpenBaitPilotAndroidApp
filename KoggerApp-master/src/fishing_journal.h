#pragma once

#include <QObject>
#include <QSqlDatabase>
#include <QUrl>
#include <QVariantMap>
#include <functional>

// One journal per installation. All calls run on the owning (GUI) thread.
// Times are Unix milliseconds. Lake and slot are firmware indices, never place ids.
class FishingJournal : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap session READ session NOTIFY changed)
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY changed)
    Q_PROPERTY(QVariantList rods READ rods NOTIFY changed)
    Q_PROPERTY(QVariantList waypoints READ waypoints NOTIFY changed)
    Q_PROPERTY(QVariantList places READ places NOTIFY changed)
    Q_PROPERTY(QVariantList pending READ pending NOTIFY changed)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(QVariantMap stats READ stats NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int gaps READ gaps NOTIFY changed)

public:
    explicit FishingJournal(const QString &path, QObject *parent = nullptr);
    ~FishingJournal() override;
    QVariantMap session() const { return session_; }
    QVariantList sessions() const { return sessions_; }
    QVariantList rods() const { return rods_; }
    QVariantList waypoints() const { return waypoints_; }
    QVariantList places() const { return places_; }
    QVariantList pending() const { return pending_; }
    QVariantList entries() const { return entries_; }
    QVariantMap stats() const { return stats_; }
    QString error() const { return error_; }
    int gaps() const { return gaps_; }

    void observeWaypoints(int lake, const QVariantList &points);
    quint32 cursor(const QString &mediaId) const;
    bool importEvent(const QString &mediaId, quint32 number, const QVariantMap &event);

    Q_INVOKABLE bool startSession(int lake, const QString &title, int rodCount, qint64 startedMs = 0);
    Q_INVOKABLE bool endSession();
    Q_INVOKABLE bool deploy(const QVariantMap &data);
    Q_INVOKABLE bool result(int entryId, const QVariantMap &data);
    Q_INVOKABLE bool edit(int entryId, const QVariantMap &data);
    Q_INVOKABLE bool dismiss(int pendingId);
    Q_INVOKABLE bool renamePlace(int placeId, const QString &name);
    Q_INVOKABLE QVariantList nearby(int lake, double lat, double lon) const;
    Q_INVOKABLE QVariantMap statistics(int sessionId, int placeId) const;
    Q_INVOKABLE bool exportCsv(const QUrl &file);
    Q_INVOKABLE void refresh();

signals:
    void changed();

private:
    bool apply(const std::function<void()> &write, bool reload = true);
    bool fail(const QString &reason);
    int place(int lake, double lat, double lon, int requested = 0, const QString &name = {});
    QSqlDatabase db_;
    QString error_;
    QVariantMap session_, stats_;
    QVariantList sessions_, rods_, waypoints_, places_, pending_, entries_;
    int gaps_ = 0;
};
