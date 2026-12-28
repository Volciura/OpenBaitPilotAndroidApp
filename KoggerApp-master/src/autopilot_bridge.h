#pragma once
#include <QObject>
#include "boat_log_transfer.h"
#include "sd_backup_transfer.h"
#include "obp_mavlink.h"
#include "autopilot_navigation_state.h"
#include <QVariantMap>
#include <QUdpSocket>
#include <QTimer>
#include <QElapsedTimer>

class FishingSync;

class AutopilotBridge : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* boatLogs READ boatLogs CONSTANT)
    Q_PROPERTY(QObject* sdBackup READ sdBackup CONSTANT)
    Q_PROPERTY(QVariantList waypoints READ waypoints NOTIFY waypointsChanged)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY profileChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool running READ running NOTIFY statusChanged)
    Q_PROPERTY(qulonglong receivedBytes READ receivedBytes NOTIFY statusChanged)
    Q_PROPERTY(bool homeAnchorEnabled READ homeAnchorEnabled NOTIFY homeAnchorChanged)
    Q_PROPERTY(bool homeAnchorAvailable READ homeAnchorAvailable NOTIFY homeAnchorChanged)
    Q_PROPERTY(bool homeAnchorWritable READ homeAnchorWritable NOTIFY homeAnchorChanged)
    Q_PROPERTY(bool homeAnchorBusy READ homeAnchorBusy NOTIFY homeAnchorChanged)
    Q_PROPERTY(QString homeAnchorStatus READ homeAnchorStatus NOTIFY homeAnchorChanged)
    Q_PROPERTY(bool navigationSupported READ navigationSupported NOTIFY navigationProfileChanged)
    Q_PROPERTY(bool navigationBusy READ navigationBusy NOTIFY navigationProfileChanged)
    Q_PROPERTY(bool navigationWritable READ navigationWritable NOTIFY navigationWritableChanged)
    Q_PROPERTY(QVariantMap navigationProfile READ navigationProfile NOTIFY navigationProfileChanged)
public:
    explicit AutopilotBridge(QObject *parent = nullptr, QString logRoot = {});
    // Optional. The owner constructs the sync object before this bridge.
    void attachFishing(FishingSync &sync) { fishing_=&sync; }
    QObject *boatLogs() { return &logs_; }
    Q_INVOKABLE bool downloadLogs();
    QObject *sdBackup() { return &backup_; }
    Q_INVOKABLE bool downloadBackup();
    QVariantList waypoints() const { return waypoints_; }
    QVariantMap profile() const { return profile_; }
    QString status() const { return status_; }
    bool running() const { return timer_.isActive(); }
    qulonglong receivedBytes() const { return receivedBytes_; }
    bool homeAnchorEnabled() const { return anchorEnabled_; }
    bool homeAnchorAvailable() const { return handshaken_ && anchorSupported_ && anchorKnown_; }
    bool homeAnchorWritable() const { return homeAnchorAvailable() && anchorSaveMode_ && !homeAnchorBusy(); }
    bool homeAnchorBusy() const { return anchorPhase_ != AnchorIdle; }
    QString homeAnchorStatus() const { return anchorStatus_; }
    bool navigationSupported() const { return handshaken_ && navigationSupported_; }
    bool navigationBusy() const;
    bool navigationWritable() const;
    QVariantMap navigationProfile() const { return navigationProfile_; }
    // true = sent now, completion is reported asynchronously. No queued writes.
    Q_INVOKABLE bool requestNavigationProfile();
    Q_INVOKABLE bool requestManeuver(int newestOffset);
    Q_INVOKABLE bool setNavigationProfile(const QVariantMap &values);
    Q_INVOKABLE bool startSmartScan(const QVariantList &corners,const QVariantMap &profile);
    Q_INVOKABLE bool stopScan();
    Q_INVOKABLE bool setHomeAnchorEnabled(bool enabled);
    Q_INVOKABLE bool saveProfile(const QVariantMap &values);
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
signals:
    void navigationFrame(QByteArray frame);
    void navigationStateChanged(bool position, bool speed, bool heading, bool transport);
    void waypointsChanged();
    void profileChanged();
    void statusChanged();
    void homeAnchorChanged();
    void navigationProfileChanged();
    void navigationWritableChanged();
    void navigationCommandFinished(int type,int result); // AP_Result, -1 = no confirmation
    void maneuverReceived(QVariantMap sample);
private:
    FishingSync *fishing_ = nullptr;
    bool fishingPending() const;
    void pumpFishing(qint64 now);
    BoatLogTransfer logs_;
    SdBackupTransfer backup_;
    void pumpLogs();
    bool logPending() const;
    bool commandReady() const;
    bool sendNavigation(quint8 type,const QByteArray &payload={});
    void resetNavigationProfile();
    void handleNavigationReply(quint16 result,const QByteArray &data,quint32 time);
    QVariantMap navigationProfile_;
    bool navigationSupported_=false, navigationSaveMode_=false;
    void consumeMavlink(const QByteArray &bytes);
    void publishNavigationState(bool reset = false);
    AutopilotNavigationState navigation_;
    unsigned publishedNavigationState_ = 0;
    bool sendPending();
    ObpMavParser mavParser_{};
    ObpTunnelRx tunnelRx_{};
    uint8_t mavSequence_=0;
    uint32_t transferId_=0;
    void subscribe();
    void protocolTick();
    void newSession();
    bool request(quint8 type, const QByteArray &payload = {});
    void consume(const QByteArray &bytes);
    void handleFrame(const QByteArray &frame);
    void clearWaypoints();
    void beginPoints();
    void beginCycle();
    void readAnchor();
    void resetAnchor();
    void finishAnchor(const QString &message);
    void handleAnchorFrame(quint16 result, const QByteArray &data);
    enum AnchorPhase { AnchorIdle, AnchorQueued, AnchorCheckMode, AnchorSet, AnchorReadBack, AnchorWaitStorage };
    AnchorPhase anchorPhase_ = AnchorIdle;
    bool anchorSupported_ = false, anchorKnown_ = false, anchorEnabled_ = false;
    bool anchorSaveMode_ = false, anchorRequested_ = false;
    quint32 anchorGeneration_ = 0, mcuTime_ = 0;
    qint64 mcuSyncAt_ = 0, anchorStartedAt_ = 0;
    QString anchorStatus_ = QStringLiteral("Подключитесь, чтобы прочитать настройку кораблика.");
    QTimer protocolTimer_;
    QElapsedTimer protocolClock_;
    QByteArray incoming_, pending_;
    quint32 session_ = 0, sequence_ = 0;
    quint8 pendingType_ = 0;
    int pointIndex_ = 0, cycleLake_ = -1, shownLake_ = -1, retries_ = 0;
    qint64 sentAt_ = 0, nextCycleAt_ = 0, lastByteAt_ = 0;
    bool handshaken_ = false, dropping_ = false;
    QVariantList waypoints_, stagedPoints_;

    void setStatus(const QString &value);
    QVariantMap profile_;
    QString status_ = QStringLiteral("Отключено. Профиль подключения хранится на телефоне.");
    QUdpSocket socket_;
    QTimer timer_;
    QElapsedTimer lastRx_;
    qulonglong receivedBytes_ = 0;
};
