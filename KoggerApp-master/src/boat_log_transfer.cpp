#include "boat_log_transfer.h"
#include "autopilot_wire.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>

namespace {
quint64 mediaId(const QByteArray &data) {
    return AutopilotWire::get32(data,4) | quint64(AutopilotWire::get32(data,8))<<32;
}
constexpr quint32 recordSize=120;
}
BoatLogTransfer::BoatLogTransfer(QString root) : store_(root) {
    delay_.setSingleShot(true);
    connect(&delay_,&QTimer::timeout,this,&BoatLogTransfer::requestReady);
    // A card is not required to export an earlier download.
    work([](BoatLogStore &s){ s.openLast(); return true; },[this] {
        status_=available()?tr("Сохранённые логи доступны без подключения."):tr("Логи ещё не загружены.");
    });
}
void BoatLogTransfer::work(std::function<bool(BoatLogStore &)> job,std::function<void()> done) {
    // Never keep a pointer into the UI object in a filesystem worker.
    using Result=std::pair<BoatLogStore,bool>;
    working_=true;
    auto *watch=new QFutureWatcher<Result>(this);
    connect(watch,&QFutureWatcher<Result>::finished,this,[this,watch,done] {
        auto result=watch->result();
        watch->deleteLater();
        working_=false;
        if(result.second) {
            store_=std::move(result.first);
            done();
        } else {
            finish(result.first.errorString());
        }
        emit changed();
    });
    watch->setFuture(QtConcurrent::run([s=store_,job]() mutable {
        const bool ok=job(s);
        return Result(std::move(s),ok);
    }));
    emit changed();
}
void BoatLogTransfer::exportCsv(const QUrl &destination) {
    if(busy() || !available() || !destination.isValid() || destination.isEmpty()) return;
    status_=tr("Сохраняем CSV…");
    work([destination](BoatLogStore &s){return s.exportCsv(destination);},[this] {
        status_=tr("Файл CSV сохранён.");
    });
}
bool BoatLogTransfer::start() {
    if(busy()) return false;
    media_=received_=0;
    file_=last_=offset_=0;
    active_=true;
    progress_.start();
    warning_.clear();
    status_=tr("Читаем состояние microSD…");
    emit changed();
    emit requestReady();
    return true;
}
void BoatLogTransfer::finish(QString message) {
    active_=false;
    delay_.stop();
    status_=message;
    emit changed();
}
void BoatLogTransfer::interrupt() {
    if(active_) finish(tr("Связь прервалась. Повторная загрузка продолжится с сохранённой записи."));
}
void BoatLogTransfer::cancel() {
    if(!active_) return;
    finish(tr("Загрузка остановлена. Уже полученные записи сохранены."));
    emit cancelled();
}
QByteArray BoatLogTransfer::payload() const {
    using namespace AutopilotWire;
    QByteArray p;
    if(media_) {
        put32(p,quint32(media_)); put32(p,quint32(media_>>32));
        put32(p,file_); put32(p,offset_);
    }
    return p;
}
void BoatLogTransfer::advance(quint32 id,quint32 offset,quint32 size) {
    if(!active_) return;
    progress_.restart();
    if(offset==size && id==last_) {
        finish(tr("Загрузка завершена. Получено записей — %1.").arg(received_)+warning_);
        return;
    }
    file_=offset==size?id+1:id;
    offset_=offset==size?0:offset;
    status_=tr("Файл %1 из %2 · %3 из %4 записей").arg(id).arg(last_)
        .arg(offset/recordSize).arg(size/recordSize)+warning_;
    delay_.start(20);
}
void BoatLogTransfer::receive(int type,int result,const QByteArray &data) {
    using namespace AutopilotWire;
    if(!active_ || working_ || type!=command()) return;
    if(result) {
        finish(result==8?tr("Команда логов недоступна. Проверьте прошивку и соединение."):
                         tr("Чтение microSD отклонено корабликом (код %1).").arg(result));
        return;
    }
    const QString invalid=tr("Неверный ответ архива. Загрузка остановлена.");
    if(type==Info) {
        if(data.size()!=28 || data[0]!=1 || get16(data,2)!=recordSize || quint8(data[1])>4) {
            finish(invalid); return;
        }
        const int state=quint8(data[1]);
        const quint64 id=mediaId(data);
        if(!state || state==2 || !id) {
            finish(!state?tr("Карта ещё не готова. Повторите загрузку позже."):
                           tr("microSD недоступна. Проверьте карту при выключенном питании."));
            return;
        }
        if(state==4) warning_=tr(" Карта заполнена.");
        if(state==3) warning_=tr(" Ошибка записи на карту.");
        if(get32(data,16)) warning_+=tr(" Пропущено записей — %1.").arg(get32(data,16));
        last_=get32(data,24);
        if(!last_) { finish(tr("На карте пока нет логов.")+warning_); return; }
        media_=id;
        status_=tr("Проверяем сохранённые файлы…");
        work([id](BoatLogStore &s){return s.open(id);},[this] {
            if(!active_) return;
            file_=store_.fileId(); offset_=store_.offset();
            if(!file_ || file_>last_) { finish(tr("Последний файл на microSD отсутствует.")); return; }
            progress_.restart();
            delay_.start(0);
        });
        return;
    }
    if(data.size()<24 || data[0]!=1 || data[3]!=0 || mediaId(data)!=media_) {
        finish(invalid); return;
    }
    const quint32 id=get32(data,12), offset=get32(data,16), size=get32(data,20);
    const int code=quint8(data[1]);
    if(code==2 && data.size()==24 && id==file_ && offset==offset_) {
        if(progress_.elapsed()>15000) finish(tr("Карта долго не отвечает. Повторите загрузку."));
        else delay_.start(60);
        return;
    }
    if(code==1 && data.size()==24 && id==file_ && offset==offset_) {
        finish(tr("Достигнут конец архива. Получено записей — %1.").arg(received_)+warning_);
        return;
    }
    if(code==3) { finish(tr("Не удалось прочитать запись на карте. Проверьте её целостность.")); return; }
    const auto bytes=data.mid(24);
    const auto count=quint32(bytes.size());
    if(code || data[2]!=1 || id<file_ || id>last_ || offset!=(id==file_?offset_:0) ||
       size>8U*1024U*1024U || size%recordSize || offset>size || count>240 ||
       count%recordSize || count>size-offset || (!count && offset!=size)) {
        finish(invalid); return;
    }
    if(!count) { advance(id,offset,size); emit changed(); return; }
    work([id,offset,bytes](BoatLogStore &s){return s.append(id,offset,bytes);},
         [this,id,offset,count,size] {
        received_+=count/recordSize;
        advance(id,offset+count,size);
    });
}
