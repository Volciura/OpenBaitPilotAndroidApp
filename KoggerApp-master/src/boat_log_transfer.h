#pragma once
#include "boat_log_store.h"
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include <QUrl>
#include <functional>

// One transfer shares the normal HELLO session and its sequence counter.
// The owner supplies transport, with radio settings and waypoint polling first.
class BoatLogTransfer final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
public:
    enum { Info=13, Read=14 };
    explicit BoatLogTransfer(QString root={});
    bool active() const { return active_; }
    bool busy() const { return active_ || working_; }
    bool available() const { return store_.hasLogs(); }
    QString status() const { return status_; }
    bool start();
    void interrupt();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void exportCsv(const QUrl &destination);
    bool ready() const { return active_ && !working_ && !delay_.isActive(); }
    int command() const { return media_ ? Read : Info; }
    QByteArray payload() const;
    void receive(int type,int result,const QByteArray &data);
signals:
    void changed();
    void requestReady();
    void cancelled();
private:
    void finish(QString message);
    void advance(quint32 id,quint32 offset,quint32 size);
    void work(std::function<bool(BoatLogStore &)> job,std::function<void()> done);
    BoatLogStore store_;
    QString status_,warning_;
    QTimer delay_;
    QElapsedTimer progress_;
    bool active_=false,working_=false;
    quint64 media_=0,received_=0;
    quint32 file_=0,offset_=0,last_=0;
};
