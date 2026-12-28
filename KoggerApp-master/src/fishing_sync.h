#pragma once

#include <QObject>
#include <QVariantMap>
#include <QVector>

class FishingJournal;

// Read-only client using the bridge's existing single in-flight request.
class FishingSync : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool historyVisible READ historyVisible WRITE setHistoryVisible NOTIFY historyVisibleChanged)
    Q_PROPERTY(int currentLake READ currentLake NOTIFY lakeChanged)
public:
    enum { Info = 17, Read = 18 };
    explicit FishingSync(FishingJournal &journal);
    bool historyVisible() const { return visible_; }
    void setHistoryVisible(bool visible);
    int currentLake() const { return lake_; }
    QString status() const { return status_; }
    void disconnectBoat();
    void observe(int lake, const QVariantList &points);
    void sample(bool temperature, double value, qint64 utcMs);
    quint8 next(qint64 now, QByteArray &request) const;
    void receive(quint8 type, quint16 result, const QByteArray &data, qint64 now);
    void timeout(qint64 now);
signals:
    void statusChanged();
    void historyVisibleChanged();
    void lakeChanged();
private:
    struct Measurement { qint64 ms; double value; };
    QVariantMap telemetry(qint64 utcMs) const;
    void finish(qint64 now, const QString &msg, int delay = 5000);
    void setMessage(const QString &msg);
    QString cardKey() const;
    FishingJournal &journal_;
    QVector<Measurement> temperature_, depth_;
    QString status_, warning_;
    quint64 media_ = 0, sampleMedia_ = 0;
    quint32 next_ = 0;
    qint64 due_ = 0;
    int lake_ = -1, sampleLake_ = -1;
    bool visible_ = false;
};
