#pragma once
#include "sd_backup_store.h"
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <functional>

// One outstanding read at a time, using the existing MAVLink tunnel.
class SdBackupTransfer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
public:
    enum { List=15, Read=16 };
    explicit SdBackupTransfer(QString root={});
    bool active() const { return active_; }
    bool busy() const { return active_ || working_; }
    bool available() const { return store_.available(); }
    QString status() const { return status_; }
    double progress() const { return fraction_; }
    bool start();
    void interrupt();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void exportZip(const QUrl &destination);
    bool ready() const { return active_ && !working_ && !delay_.isActive(); }
    int command() const { return command_; }
    QByteArray payload() const;
    void receive(int type,int result,const QByteArray &data);
signals:
    void changed();
    void requestReady();
    void cancelled();
private:
    void work(std::function<bool(SdBackupStore &)> job,std::function<void(bool)> done);
    void finish(const QString &message);
    void advance();
    void display(quint32 done,bool verifying);
    SdBackupStore store_;
    QTimer delay_;
    QElapsedTimer progressClock_;
    QString status_, name_;
    bool active_=false, working_=false, retry_=false, identity_=false;
    double fraction_=-1;
    int command_=List;
    quint64 media_=0, total_=0;
    quint32 token_=0, index_=0, offset_=0, size_=0, checked_=0;
};
