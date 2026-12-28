#include "sd_backup_transfer.h"
#include "autopilot_wire.h"
#include <QFutureWatcher>
#include <QLocale>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>

namespace {
constexpr int headerSize=32, chunkSize=288;
enum Reply { Data, End, Busy, Error, Active };
QString amount(quint64 n) {
    return QLocale(QLocale::Russian).formattedDataSize(qint64(n),1,QLocale::DataSizeSIFormat);
}
}

SdBackupTransfer::SdBackupTransfer(QString root) : store_(root) {
    delay_.setSingleShot(true);
    connect(&delay_,&QTimer::timeout,this,&SdBackupTransfer::requestReady);
    work([](SdBackupStore &s){return s.openLast();},[this](bool) {
        status_=available()?tr("Последняя полная копия доступна без кораблика."):
                            tr("Копий пока нет. Остановите кораблик и завершите рейс перед выгрузкой.");
    });
}

void SdBackupTransfer::work(std::function<bool(SdBackupStore &)> job,std::function<void(bool)> done) {
    using Result=std::pair<SdBackupStore,bool>;
    working_=true;
    auto *watch=new QFutureWatcher<Result>(this);
    connect(watch,&QFutureWatcher<Result>::finished,this,[this,watch,done] {
        auto result=watch->result();
        watch->deleteLater();
        store_=std::move(result.first);
        working_=false;
        done(result.second);
        emit changed();
    });
    watch->setFuture(QtConcurrent::run([s=store_,job]() mutable {
        const bool ok=job(s);
        return Result(std::move(s),ok);
    }));
    emit changed();
}

bool SdBackupTransfer::start() {
    if(busy()) return false;
    do { token_=QRandomGenerator::global()->generate(); } while(!token_);
    command_=List;
    index_=offset_=size_=checked_=0;
    media_=total_=0;
    identity_=retry_=false;
    fraction_=-1;
    active_=true;
    status_=tr("Получаем список файлов автопилота…");
    progressClock_.start();
    emit changed();
    emit requestReady();
    return true;
}

void SdBackupTransfer::finish(const QString &message) {
    active_=false;
    delay_.stop();
    fraction_=-1;
    status_=message;
    emit changed();
}
void SdBackupTransfer::interrupt() {
    if(active_) finish(tr("Связь прервалась. Подключитесь и повторите выгрузку для продолжения."));
}
void SdBackupTransfer::cancel() {
    if(!active_) return;
    finish(tr("Выгрузка остановлена. Повторите её, чтобы продолжить с сохранённого места."));
    emit cancelled();
}
void SdBackupTransfer::exportZip(const QUrl &url) {
    if(busy() || !available() || !url.isValid() || url.isEmpty()) return;
    status_=tr("Сохраняем ZIP…");
    work([url](SdBackupStore &s){return s.exportZip(url);},[this](bool ok) {
        finish(ok?tr("ZIP сохранён. Его можно перенести на компьютер."):store_.errorString());
    });
}

QByteArray SdBackupTransfer::payload() const {
    using namespace AutopilotWire;
    QByteArray p;
    put32(p,quint32(media_)); put32(p,quint32(media_>>32));
    put32(p,token_); put32(p,index_); put32(p,offset_);
    return p;
}
void SdBackupTransfer::display(quint32 done,bool verifying) {
    fraction_=size_?double(done)/size_:-1.;
    status_=tr("%1 · %2 · %3 из %4 · готово файлов %5")
        .arg(verifying?tr("Проверка"):tr("Приём"),name_,amount(done),amount(size_)).arg(index_);
}
void SdBackupTransfer::advance() {
    if(!active_) return;
    if(store_.complete()) {
        total_+=size_;
        identity_|=name_==QStringLiteral("OBP/MEDIA.ID");
        ++index_;
        command_=List;
        offset_=0;
        fraction_=-1;
        status_=tr("Проверено файлов %1 · %2").arg(index_).arg(amount(total_));
    } else {
        offset_=store_.offset();
        display(offset_,false);
    }
    checked_=0;
    progressClock_.restart();
    delay_.start(0);
}

void SdBackupTransfer::receive(int type,int result,const QByteArray &data) {
    using namespace AutopilotWire;
    if(!active_ || working_ || type!=command_) return;
    if(result) {
        finish(result==8?tr("Обновите прошивку STM32 для выгрузки Black Box. Отдельная загрузка CSV доступна на прежней версии."):
               result==10?tr("Карта недоступна или сменилась. Проверьте microSD и повторите выгрузку."):
               tr("STM32 отклонил запрос файлов, код %1.").arg(result));
        return;
    }
    const auto invalid=[this]{finish(tr("Неверный ответ STM32. Выгрузка прервана."));};
    if(data.size()<headerSize || data[0]!=1 || data[3] || get32(data,12)!=token_ ||
       get32(data,16)!=index_ || get32(data,20)!=offset_) return invalid();
    quint64 id=get32(data,4)|(quint64(get32(data,8))<<32);
    if(!id || (media_ && id!=media_)) return invalid();
    const auto state=quint8(data[1]);
    const auto size=get32(data,24), crc=get32(data,28);
    if(state!=Data && data.size()!=headerSize) return invalid();
    if(state==Busy) {
        if(type==Read && crc>checked_ && crc<=offset_) {
            checked_=crc;
            display(checked_,true);
            progressClock_.restart();
            emit changed();
        }
        if(progressClock_.elapsed()>30000) finish(tr("Карта долго не отвечает. Повторите выгрузку."));
        else delay_.start(80);
        return;
    }
    if(state==Active) {
        finish(tr("Идёт рейс. Завершите его и повторите выгрузку после остановки."));
        return;
    }
    if(state==Error) {
        finish(tr("Ошибка чтения microSD, код %1. Повторите выгрузку.").arg(quint8(data[2])));
        return;
    }
    if(state==End && type==List) {
        if(!identity_) return invalid();
        status_=tr("Завершаем проверку…");
        work([](SdBackupStore &s){return s.finish();},[this](bool ok) {
            if(active_) finish(ok?tr("Выгрузка завершена. Файлов %1 · %2. Сохраните ZIP для ПК.")
                                .arg(index_).arg(amount(total_)):store_.errorString());
        });
        return;
    }
    if(state!=Data || data[2]) return invalid();
    const auto bytes=data.mid(headerSize);
    if(type==List) {
        static const QRegularExpression allowed(QStringLiteral(
            "\\AOBP/(?:MEDIA\\.ID|(?!00000000)[0-9A-F]{8}\\.(?:OBP|BBX))\\z"));
        name_=QString::fromLatin1(bytes);
        if(index_==std::numeric_limits<quint32>::max() || crc || !allowed.match(name_).hasMatch()
           || (name_==QStringLiteral("OBP/MEDIA.ID") && size!=16)) return invalid();
        const bool first=!media_;
        media_=id;
        size_=size;
        command_=Read;
        retry_=false;
        status_=tr("Проверяем сохранённую часть %1…").arg(name_);
        work([first,id,name=name_,size](SdBackupStore &s) {
            return (!first || s.begin(id)) && s.select(name,size);
        },[this](bool ok) {
            if(!active_) return;
            if(!ok) { finish(store_.errorString()); return; }
            // Even a complete local copy must be verified by the card at EOF.
            offset_=store_.offset();
            display(0,offset_!=0);
            progressClock_.restart();
            delay_.start(0);
        });
        return;
    }
    if(size!=size_ || offset_>size_ || quint32(bytes.size())!=qMin(quint32(chunkSize),size_-offset_))
        return invalid();
    work([offset=offset_,bytes,crc](SdBackupStore &s){return s.append(offset,bytes,crc);},[this](bool ok) {
        if(!active_) return;
        if(ok) { advance(); return; }
        if(!retry_ && store_.restartRequired()) {
            retry_=true;
            offset_=checked_=0;
            progressClock_.restart();
            status_=tr("Проверка не прошла. Получаем %1 заново…").arg(name_);
            delay_.start(0);
        } else finish(store_.errorString());
    });
}
