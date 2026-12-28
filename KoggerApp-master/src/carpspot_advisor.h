#pragma once
#include "carpspot_survey.h"
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <functional>

class FishingJournal;
class FishingSync;

// Read-only with respect to the autopilot. The only persisted state belongs
// to the phone. Workers use copies and never touch the GUI's SQLite connection.
class CarpSpotAdvisor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool weatherBusy READ weatherBusy NOTIFY changed)
    Q_PROPERTY(bool hasSurvey READ hasSurvey NOTIFY changed)
    Q_PROPERTY(bool mapVisible READ mapVisible WRITE setMapVisible NOTIFY changed)
    Q_PROPERTY(int echoLayer READ echoLayer WRITE setEchoLayer NOTIFY changed)
    Q_PROPERTY(QVariantList echoCells READ echoCells NOTIFY changed)
    Q_PROPERTY(int echoCellCount READ echoCellCount NOTIFY changed)
    Q_PROPERTY(QVariantMap echoStats READ echoStats NOTIFY changed)
    Q_PROPERTY(int lake READ lake NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString weatherStatus READ weatherStatus NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString advice READ advice NOTIFY changed)
    Q_PROPERTY(QStringList warnings READ warnings NOTIFY changed)
    Q_PROPERTY(QString selectedId READ selectedId NOTIFY changed)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(QVariantList markers READ markers NOTIFY changed)
    Q_PROPERTY(QVariantMap options READ options NOTIFY changed)
    Q_PROPERTY(QVariantMap conditions READ conditions NOTIFY changed)

public:
    using Collector=std::function<QVector<CarpSpot::Sample>(QString*)>;
    using Downloader=std::function<QByteArray(const QUrl&)>;
    CarpSpotAdvisor(FishingJournal &journal,FishingSync &sync,const QString &root,
                    Collector collect,Downloader download={});
    bool busy() const { return busy_; }
    bool weatherBusy() const { return fetching_; }
    bool hasSurvey() const { return !survey_.isEmpty(); }
    int lake() const { return lake_; }
    bool mapVisible() const { return mapVisible_; }
    void setMapVisible(bool visible);
    int echoLayer() const { return echoLayer_; }
    void setEchoLayer(int layer);
    QVariantList echoCells() const;
    int echoCellCount() const { return echoCells().size(); }
    QVariantMap echoStats() const { return echoStats_; }
    Q_INVOKABLE void showEchoMap();
    QString status() const { return status_; }
    QString weatherStatus() const { return weatherStatus_; }
    QString summary() const { return summary_; }
    QString error() const { return error_; }
    QString advice() const { return advice_; }
    QStringList warnings() const { return warnings_; }
    QString selectedId() const { return selected_; }
    QVariantList rows() const { return rows_; }
    QVariantList markers() const;
    QVariantMap options() const { return options_; }
    QVariantMap conditions() const { return conditions_; }
    void observeWater(double temperature,qint64 measuredMs);
    void setForeground(bool active);
    Q_INVOKABLE void analyze(int lake,const QVariantMap &options);
    Q_INVOKABLE void recalculate(const QVariantMap &options);
    Q_INVOKABLE void restore(int lake);
    Q_INVOKABLE void fetchWeather();
    Q_INVOKABLE void annotate(const QString &id,const QVariantMap &changes);
    Q_INVOKABLE void focus(const QString &id);
    Q_INVOKABLE QVariantMap snapshot(const QString &id) const;
    Q_INVOKABLE void clear();

signals:
    void changed();
    void focusRequested(double lat,double lon,double radius);

private:
    FishingJournal &journal_;
    FishingSync &sync_;
    QString root_;
    Collector collector_;
    Downloader downloader_;
    QTimer refresh_, journalDelay_;
    bool foreground_=true, busy_=false, fetching_=false, mapVisible_=true;
    int echoLayer_=0;
    QVariantMap echoStats_;
    QVariantList measured_, echoCells_;
    void refreshEchoCells();
    int lake_=-1, liveLake_=-1;
    quint64 generation_=0;
    qint64 scanned_=0, manualAt_=0, liveAt_=0, fetched_=0, lastTry_=0;
    double liveC_=0;
    QString selected_, status_, error_, summary_, advice_, weatherStatus_, weatherError_, diskError_;
    QStringList warnings_;
    QVariantMap options_, survey_, annotations_, conditions_;
    QVariantList rows_, lastEntries_, lastPlaces_, lastWaypoints_;
    QByteArray forecast_;
    QUrl url_;
    void fail(const QString &message);
    void setSurvey(int lake,const QVariantMap &survey,qint64 scanned,const QVariantMap &options);
    void update();
    void maybeWeather();
    void save();
    QString path(int lake) const;
};
