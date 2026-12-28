#include "fishing_journal.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

void require(bool ok, const QString &message)
{
    if (!ok) throw message;
}

// A failed SQL statement aborts the whole operation, including the SD cursor.
QSqlQuery run(const QSqlDatabase &db, const QString &sql, const QVariantList &args = {})
{
    QSqlQuery q(db);
    if (!q.prepare(sql)) throw q.lastError().text();
    for (const auto &v : args) q.addBindValue(v);
    if (!q.exec()) throw q.lastError().text();
    return q;
}

QVariantMap row(const QSqlQuery &q)
{
    QVariantMap m;
    const auto rec = q.record();
    for (int i = 0; i < rec.count(); ++i)
        m.insert(rec.fieldName(i), q.value(i));
    return m;
}

QVariantMap one(const QSqlDatabase &db, const QString &sql, const QVariantList &args = {})
{
    auto q = run(db, sql, args);
    if (q.next()) return row(q);
    if (q.lastError().isValid()) throw q.lastError().text();
    return {};
}

QVariantList all(const QSqlDatabase &db, const QString &sql, const QVariantList &args = {})
{
    auto q = run(db, sql, args);
    QVariantList result;
    while (q.next()) result.append(row(q));
    if (q.lastError().isValid()) throw q.lastError().text();
    return result;
}

QString json(const QVariantMap &values)
{
    return QString::fromUtf8(QJsonDocument::fromVariant(values).toJson(QJsonDocument::Compact));
}

QVariantMap unjson(const QVariant &text)
{
    return QJsonDocument::fromJson(text.toByteArray()).toVariant().toMap();
}

bool validLake(int lake) { return lake >= 0 && lake <= 9; }
int e7(double d) { return int(std::round(d * 1e7)); }

double coordinate(const QVariant &value, int limit)
{
    bool ok = false;
    const auto v = value.toDouble(&ok);
    require(!value.isNull() && ok && std::isfinite(v) && std::abs(v) <= limit,
            QStringLiteral("Проверьте координаты точки."));
    return e7(v) / 1e7;
}

qint64 timestamp(const QVariant &value, qint64 fallback)
{
    if (!value.isValid()) return fallback;
    bool ok = false;
    auto t = value.toLongLong(&ok);
    require(ok && t > 0, QStringLiteral("Укажите дату и время события."));
    return t;
}

QString textField(const QVariant &v)
{
    // Binding a null QString would write an SQL NULL instead of empty text.
    auto s = v.toString().trimmed();
    return s.isNull() ? QStringLiteral("") : s;
}

double distanceM(double lat, double lon, double lat2, double lon2)
{
    constexpr double rad = 3.141592653589793 / 180;
    const double s = std::sin((lat - lat2) * rad / 2);
    const double t = std::sin((lon - lon2) * rad / 2);
    return 12742000 * std::asin(std::sqrt(std::clamp(s*s + std::cos(lat*rad)
                                              * std::cos(lat2*rad)*t*t, 0.0, 1.0)));
}

QVariantMap pendingRecord(QVariantMap m)
{
    const auto event = unjson(m.take("payload"));
    m.insert(event);
    m["lat"] = event.value("latitude");
    m["lon"] = event.value("longitude");
    m["actualLat"] = event.value("actualLatitude");
    m["actualLon"] = event.value("actualLongitude");
    m["timeMs"] = event.value("utcMs").toLongLong() > 0
                ? event.value("utcMs") : m.value("receivedMs");
    return m;
}

struct Totals {
    int deployments = 0, carp = 0, other = 0, lost = 0, miss = 0, blank = 0, feed = 0;
    int later = 0, active = 0;
    qint64 ms = 0, confirmedMs = 0;
    double weight = 0, maxKg = 0;
    void add(const QVariantMap &item, qint64 now) {
        const auto outcome = item.value("outcome").toString();
        if (outcome == "feed") { ++feed; return; }
        ++deployments;
        const auto end = item.value("endedMs").toLongLong();
        const auto duration = qMax<qint64>(0, (end ? end : now) - item.value("startedMs").toLongLong());
        ms += duration;
        if (end && outcome != "later") confirmedMs += duration;
        if (outcome == "active") ++active;
        else if (outcome == "later") ++later;
        else if (outcome == "carp") ++carp;
        else if (outcome == "other") ++other;
        else if (outcome == "lost") ++lost;
        else if (outcome == "miss") ++miss;
        else if (outcome == "blank") ++blank;
        const auto kg = item.value("weightKg").toDouble();
        weight += kg;
        maxKg = qMax(maxKg, kg);
    }
    QVariantMap values() const {
        return {{"deployments", deployments}, {"activeHours", ms / 3600000.0},
                {"hours", ms / 3600000.0}, {"carp", carp}, {"other", other},
                {"confirmedHours", confirmedMs / 3600000.0}, {"maxKg", maxKg},
                {"lost", lost}, {"miss", miss}, {"blank", blank}, {"feed", feed},
                {"later", later}, {"active", active}, {"bites", carp + other + lost + miss},
                {"weightKg", weight}};
    }
};
}

FishingJournal::FishingJournal(const QString &path, QObject *parent)
    : QObject(parent), db_(QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString()))
{
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        fail(QStringLiteral("Недоступна папка журнала рыбалок."));
        return;
    }
    db_.setDatabaseName(path);
    if (!db_.open()) { fail(db_.lastError().text()); return; }
    try {
        run(db_, "PRAGMA foreign_keys=ON");
        const auto version = one(db_, "PRAGMA user_version").value("user_version").toInt();
        require(version <= 1, QStringLiteral("Для этого журнала нужна более новая версия приложения."));
        if (version == 1) { refresh(); return; }
    } catch (const QString &message) {
        db_.close();
        fail(message);
        return;
    }
    if (!apply([&] {
        run(db_, "CREATE TABLE sessions (id INTEGER PRIMARY KEY, lake INTEGER NOT NULL,"
                 " title TEXT NOT NULL, rodCount INTEGER NOT NULL, startedMs INTEGER NOT NULL,"
                 " endedMs INTEGER NOT NULL DEFAULT 0)");
        run(db_, "CREATE UNIQUE INDEX one_session ON sessions(endedMs) WHERE endedMs=0");
        run(db_, "CREATE TABLE places (id INTEGER PRIMARY KEY, lake INTEGER NOT NULL,"
                 " latE7 INTEGER NOT NULL, lonE7 INTEGER NOT NULL, name TEXT NOT NULL,"
                 " UNIQUE(lake,latE7,lonE7))");
        // New assignments never move a place. A slot may lead to many places over time.
        run(db_, "CREATE TABLE assignments (id INTEGER PRIMARY KEY, lake INTEGER NOT NULL,"
                 " slot INTEGER NOT NULL, placeId INTEGER NOT NULL REFERENCES places(id),"
                 " latE7 INTEGER NOT NULL, lonE7 INTEGER NOT NULL, side INTEGER NOT NULL,"
                 " startedMs INTEGER NOT NULL, endedMs INTEGER NOT NULL DEFAULT 0)");
        run(db_, "CREATE UNIQUE INDEX current_slot ON assignments(lake,slot) WHERE endedMs=0");
        run(db_, "CREATE INDEX assignment_history ON assignments(placeId,id)");
        run(db_, "CREATE TABLE events (id INTEGER PRIMARY KEY, media TEXT NOT NULL,"
                 " number INTEGER NOT NULL, kind TEXT NOT NULL, payload TEXT NOT NULL,"
                 " receivedMs INTEGER NOT NULL, state TEXT NOT NULL, UNIQUE(media,number))");
        run(db_, "CREATE INDEX pending_events ON events(state)");
        run(db_, "CREATE TABLE entries (id INTEGER PRIMARY KEY, sessionId INTEGER NOT NULL REFERENCES sessions(id),"
                 " placeId INTEGER NOT NULL REFERENCES places(id), eventId INTEGER UNIQUE REFERENCES events(id),"
                 " slot INTEGER NOT NULL, rod INTEGER NOT NULL, latE7 INTEGER NOT NULL, lonE7 INTEGER NOT NULL,"
                 " actualLatE7 INTEGER, actualLonE7 INTEGER, startedMs INTEGER NOT NULL, endedMs INTEGER NOT NULL,"
                 " outcome TEXT NOT NULL, weightKg REAL, species TEXT NOT NULL DEFAULT '',"
                 " note TEXT NOT NULL DEFAULT '', extra TEXT NOT NULL DEFAULT '{}')");
        run(db_, "CREATE UNIQUE INDEX active_rod ON entries(sessionId,rod) WHERE outcome='active'");
        run(db_, "CREATE INDEX timeline ON entries(sessionId,rod,startedMs)");
        run(db_, "PRAGMA user_version=1");
    })) db_.close();
}

FishingJournal::~FishingJournal()
{
    const auto connection = db_.connectionName();
    db_.close();
    db_ = {};
    if (!connection.isEmpty()) QSqlDatabase::removeDatabase(connection);
}

bool FishingJournal::fail(const QString &reason)
{
    error_ = reason;
    emit changed();
    return false;
}

bool FishingJournal::apply(const std::function<void()> &write, bool reload)
{
    if (!db_.isOpen()) return fail(error_.isEmpty() ? QStringLiteral("Журнал недоступен.") : error_);
    if (!db_.transaction()) return fail(db_.lastError().text());
    try {
        write();
        if (!db_.commit()) throw db_.lastError().text();
    } catch (const QString &message) {
        db_.rollback();
        return fail(message);
    }
    if (reload) { error_.clear(); refresh(); }
    return true;
}

void FishingJournal::refresh()
{
    if (!db_.isOpen()) return;
    try {
        auto sessions = all(db_, "SELECT * FROM sessions ORDER BY startedMs DESC,id DESC");
        const auto session = one(db_, "SELECT * FROM sessions WHERE endedMs=0");
        auto waypoints = all(db_, "SELECT a.lake,a.slot,a.placeId,p.name,a.latE7/1e7 lat,"
                             " a.lonE7/1e7 lon,a.side,a.startedMs FROM assignments a"
                             " JOIN places p ON p.id=a.placeId WHERE a.endedMs=0 ORDER BY a.lake,a.slot");
        auto places = all(db_, "SELECT p.id,p.lake,p.name,p.latE7/1e7 lat,p.lonE7/1e7 lon,"
                          " coalesce((SELECT slot FROM assignments WHERE placeId=p.id"
                          " ORDER BY id DESC LIMIT 1),0) lastSlot,"
                          " coalesce((SELECT slot FROM assignments WHERE placeId=p.id AND endedMs=0"
                          " ORDER BY id DESC LIMIT 1),0) currentSlot FROM places p ORDER BY p.id DESC");
        auto entries = all(db_, "SELECT e.id,e.sessionId,e.placeId,e.slot,e.rod,p.lake,p.name,"
                           " e.latE7/1e7 lat,e.lonE7/1e7 lon,e.actualLatE7/1e7 actualLat,"
                           " e.actualLonE7/1e7 actualLon,e.startedMs,e.endedMs,e.outcome,"
                           " coalesce(e.weightKg,0) weightKg,e.species,e.note,e.extra,"
                           " v.media,v.number,v.payload FROM entries e JOIN places p ON p.id=e.placeId"
                           " LEFT JOIN events v ON v.id=e.eventId ORDER BY e.startedMs DESC,e.id DESC");
        auto pending = all(db_, "SELECT id,media,number,payload,receivedMs FROM events WHERE state='pending' ORDER BY id");
        const int gaps = one(db_, "SELECT count(*) n FROM events WHERE kind='gap'").value("n").toInt();
        QHash<int, Totals> placeStats, sessionStats;
        QHash<int, int> lastSlots;
        QHash<int, QVariantMap> occupied;
        const qint64 now = nowMs();
        for (auto &v : entries) {
            auto m = v.toMap();
            const auto payload = unjson(m.take("payload"));
            m["extra"] = unjson(m.value("extra"));
            m["telemetry"] = payload.value("telemetry").toMap();
            m["side"] = payload.value("side");
            m["flags"] = payload.value("flags");
            m["source"] = payload.isEmpty() ? "manual" : "boat";
            // A typed SQL NULL can look like an empty string in QML. Do not
            // turn an unavailable GPS fix into (0,0) in the history card.
            if (m.value("actualLat").isNull() || m.value("actualLon").isNull()) {
                m.remove("actualLat");
                m.remove("actualLon");
            }
            const auto id = m.value("placeId").toInt();
            placeStats[id].add(m, now);
            sessionStats[m.value("sessionId").toInt()].add(m, now);
            if (!lastSlots.contains(id)) lastSlots[id] = m.value("slot").toInt();
            if (m.value("outcome") == "active") occupied[m.value("rod").toInt()] = m;
            v = m;
        }
        for (auto &v : places) {
            auto m = v.toMap();
            const auto id = m.value("id").toInt();
            m.insert(placeStats.value(id).values());
            if (!m.value("lastSlot").toInt()) m["lastSlot"] = lastSlots.value(id);
            m["latitude"] = m.value("lat");
            m["longitude"] = m.value("lon");
            v = m;
        }
        for (auto &v : sessions) {
            auto m = v.toMap();
            m.insert(sessionStats.value(m.value("id").toInt()).values());
            v = m;
        }
        QVariantList rods;
        for (int i = 1; i <= session.value("rodCount").toInt(); ++i) {
            auto m = occupied.value(i);
            m["rod"] = i;
            m["entryId"] = m.value("id").toInt();
            rods.append(m);
        }
        for (auto &v : pending) v = pendingRecord(v.toMap());
        session_ = session;
        sessions_ = std::move(sessions);
        rods_ = std::move(rods);
        waypoints_ = std::move(waypoints);
        places_ = std::move(places);
        entries_ = std::move(entries);
        pending_ = std::move(pending);
        stats_ = sessionStats.value(session_.value("id").toInt()).values();
        gaps_ = gaps;
        emit changed();
    } catch (const QString &message) {
        fail(message);
    }
}

QVariantMap FishingJournal::statistics(int sessionId, int placeId) const
{
    Totals result;
    const auto now = nowMs();
    for (const auto &v : entries_) {
        const auto entry = v.toMap();
        if (sessionId && entry.value("sessionId").toInt() != sessionId) continue;
        if (placeId && entry.value("placeId").toInt() != placeId) continue;
        result.add(entry, now);
    }
    return result.values();
}

int FishingJournal::place(int lake, double lat, double lon, int requested, const QString &name)
{
    if (requested > 0) {
        require(!one(db_, "SELECT id FROM places WHERE id=? AND lake=?", {requested, lake}).isEmpty(),
                QStringLiteral("Выберите место на этом озере."));
        return requested;
    }
    const auto existing = one(db_, "SELECT id FROM places WHERE lake=? AND latE7=? AND lonE7=?",
                              {lake, e7(lat), e7(lon)});
    if (!existing.isEmpty()) return existing.value("id").toInt();
    auto id = run(db_, "INSERT INTO places(lake,latE7,lonE7,name) VALUES(?,?,?,?)",
                  {lake, e7(lat), e7(lon), textField(name)}).lastInsertId().toInt();
    if (name.trimmed().isEmpty())
        run(db_, "UPDATE places SET name=? WHERE id=?", {QStringLiteral("Место %1").arg(id), id});
    return id;
}

void FishingJournal::observeWaypoints(int lake, const QVariantList &points)
{
    if (!validLake(lake)) return;
    // The bridge only calls this with a complete snapshot. A disconnect is not a deletion.
    QMap<int, QVariantMap> next, previous;
    for (const auto &v : points) {
        const auto p = v.toMap();
        const int slot = p.value("number", -1).toInt();
        if (!slot) continue; // Home is never a fishing place.
        if (slot < 1 || slot > 9 || next.contains(slot)) return;
        next.insert(slot, p);
    }
    for (const auto &v : waypoints_) {
        const auto p = v.toMap();
        if (p.value("lake").toInt() == lake) previous.insert(p.value("slot").toInt(), p);
    }
    for (int slot = 1; slot <= 9; ++slot) {
        if (!next.contains(slot) || !previous.contains(slot)) continue;
        const auto n = next.value(slot), p = previous.value(slot);
        if (n.value("latitude").toDouble() == p.value("lat").toDouble()
                && n.value("longitude").toDouble() == p.value("lon").toDouble()
                && n.value("approachSide").toInt() == p.value("side").toInt()) {
            previous.remove(slot);
            next.remove(slot);
        }
    }
    if (next.isEmpty() && previous.isEmpty()) return;
    apply([&] {
        const auto now = nowMs();
        for (auto it = previous.cbegin(); it != previous.cend(); ++it)
            run(db_, "UPDATE assignments SET endedMs=? WHERE lake=? AND slot=? AND endedMs=0",
                {now, lake, it.key()});
        for (auto it = next.cbegin(); it != next.cend(); ++it) {
            const auto &p = it.value();
            const auto lat = coordinate(p.value("latitude"), 90);
            const auto lon = coordinate(p.value("longitude"), 180);
            const auto old = previous.value(it.key());
            const int preserve = old.value("lat").toDouble() == lat && old.value("lon").toDouble() == lon
                ? old.value("placeId").toInt() : 0;
            const auto id = place(lake, lat, lon, preserve);
            run(db_, "INSERT INTO assignments(lake,slot,placeId,latE7,lonE7,side,startedMs)"
                     " VALUES(?,?,?,?,?,?,?)", {lake, it.key(), id, e7(lat), e7(lon),
                                                p.value("approachSide").toInt(), now});
        }
    });
}

QVariantList FishingJournal::nearby(int lake, double lat, double lon) const
{
    QVariantList list;
    for (const auto &v : places_) {
        auto m = v.toMap();
        if (m.value("lake").toInt() != lake) continue;
        const auto d = distanceM(lat, lon, m.value("lat").toDouble(), m.value("lon").toDouble());
        if (d <= 50.0) { m["distanceM"] = d; list.append(m); }
    }
    std::sort(list.begin(), list.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value("distanceM").toDouble() < b.toMap().value("distanceM").toDouble();
    });
    return list;
}

bool FishingJournal::renamePlace(int placeId, const QString &name)
{
    return apply([&] {
        require(!name.trimmed().isEmpty(), QStringLiteral("Введите название места."));
        require(run(db_, "UPDATE places SET name=? WHERE id=?", {name.trimmed(), placeId})
                .numRowsAffected() == 1, QStringLiteral("Место не найдено."));
    });
}

quint32 FishingJournal::cursor(const QString &mediaId) const
{
    if (!db_.isOpen()) return 0;
    try {
        return one(db_, "SELECT max(number) n FROM events WHERE media=?", {mediaId}).value("n").toUInt();
    } catch (const QString &) { return 0; }
}

bool FishingJournal::importEvent(const QString &mediaId, quint32 number, const QVariantMap &event)
{
    const auto kind = event.value("kind").toString();
    if (mediaId.isEmpty() || !number) return fail(QStringLiteral("Некорректный номер события."));
    if (number <= cursor(mediaId)) return true;
    const auto slot = event.value("slot", -1).toInt();
    const auto flags = event.value("flags").toInt();
    const bool pending = kind == "drop" && slot > 0 && !(flags & 4);
    const auto received = nowMs();
    const auto payload = json(event);
    int eventId = 0;
    if (!apply([&] {
        require(number == cursor(mediaId) + 1, QStringLiteral("Нарушена последовательность событий SD."));
        require(kind == "drop" || kind == "save" || kind == "gap", QStringLiteral("Неизвестный тип события."));
        if (kind != "gap" && !(flags & 4)) {
            require(validLake(event.value("lake", -1).toInt()) && slot >= 0 && slot <= 9,
                    QStringLiteral("Некорректная точка с кораблика."));
            coordinate(event.value("latitude"), 90);
            coordinate(event.value("longitude"), 180);
        }
        // SAVE is historical evidence only. Replaying a card must never change a live assignment.
        eventId = run(db_, "INSERT INTO events(media,number,kind,payload,receivedMs,state) VALUES(?,?,?,?,?,?)",
                      {mediaId, number, kind, payload, received, pending ? "pending" : "archive"})
                      .lastInsertId().toInt();
    }, false)) return false;
    // Do not reload years of history for every record in a card backlog.
    if (pending)
        pending_.append(pendingRecord({{"id", eventId}, {"media", mediaId}, {"number", number},
                                       {"payload", payload}, {"receivedMs", received}}));
    if (kind == "gap") ++gaps_;
    if (pending || kind == "gap") emit changed();
    return true;
}

bool FishingJournal::dismiss(int pendingId)
{
    return apply([&] {
        require(run(db_, "UPDATE events SET state='ignored' WHERE id=? AND state='pending'",
                    {pendingId}).numRowsAffected() == 1, QStringLiteral("Событие уже обработано."));
    });
}

bool FishingJournal::startSession(int lake, const QString &title, int rodCount, qint64 startedMs)
{
    return apply([&] {
        const auto now = nowMs();
        if (!startedMs) startedMs = now;
        require(validLake(lake) && rodCount >= 1 && rodCount <= 12,
                QStringLiteral("Укажите озеро от 0 до 9 и от 1 до 12 удилищ."));
        require(startedMs > 0 && startedMs <= now, QStringLiteral("Проверьте начало рыбалки."));
        require(one(db_, "SELECT id FROM sessions WHERE endedMs=0 OR endedMs>? LIMIT 1", {startedMs}).isEmpty(),
                QStringLiteral("В это время уже идёт другая рыбалка."));
        run(db_, "INSERT INTO sessions(lake,title,rodCount,startedMs) VALUES(?,?,?,?)",
            {lake, textField(title), rodCount, startedMs});
    });
}

bool FishingJournal::endSession()
{
    return apply([&] {
        const auto now = nowMs();
        const int id = session_.value("id").toInt();
        require(id && now >= session_.value("startedMs").toLongLong(),
                QStringLiteral("Нет активной рыбалки или сбились часы."));
        require(one(db_, "SELECT id FROM entries WHERE sessionId=? AND (startedMs>? OR endedMs>?) LIMIT 1",
                    {id, now, now}).isEmpty(), QStringLiteral("Проверьте часы телефона."));
        run(db_, "UPDATE entries SET endedMs=?,outcome='later' WHERE sessionId=? AND outcome='active'", {now, id});
        require(run(db_, "UPDATE sessions SET endedMs=? WHERE id=? AND endedMs=0", {now, id})
                .numRowsAffected() == 1, QStringLiteral("Рыбалка уже завершена."));
    });
}

bool FishingJournal::deploy(const QVariantMap &data)
{
    return apply([&] {
        const int sessionId = data.value("sessionId", session_.value("id")).toInt();
        const auto trip = one(db_, "SELECT * FROM sessions WHERE id=?", {sessionId});
        require(!trip.isEmpty(), QStringLiteral("Сначала выберите рыбалку."));
        const int lake = trip.value("lake").toInt();
        const bool feed = data.value("feedOnly").toBool();
        const int rod = feed ? 0 : data.value("rod").toInt();
        require(feed || (rod >= 1 && rod <= trip.value("rodCount").toInt()),
                QStringLiteral("Выберите удилище этой рыбалки."));
        const int pendingId = data.value("pendingId").toInt();
        QVariantMap event;
        if (pendingId) {
            event = unjson(one(db_, "SELECT payload FROM events WHERE id=? AND state='pending'",
                               {pendingId}).value("payload"));
            require(!event.isEmpty(), QStringLiteral("Завоз уже обработан."));
        }
        const auto &source = pendingId ? event : data;
        require(source.value("lake", lake).toInt() == lake,
                QStringLiteral("Точка относится к другому озеру."));
        const int slot = source.value("slot", 0).toInt();
        require(slot >= (pendingId ? 1 : 0) && slot <= 9, QStringLiteral("Проверьте номер точки."));
        const double lat = coordinate(source.value(pendingId ? "latitude" : "lat"), 90);
        const double lon = coordinate(source.value(pendingId ? "longitude" : "lon"), 180);
        QVariant actualLat, actualLon;
        if (source.contains("actualLatitude") || source.contains("actualLongitude")
                || source.contains("actualLat") || source.contains("actualLon")) {
            actualLat = e7(coordinate(source.value(pendingId ? "actualLatitude" : "actualLat"), 90));
            actualLon = e7(coordinate(source.value(pendingId ? "actualLongitude" : "actualLon"), 180));
        }
        const auto now = nowMs();
        const auto start = timestamp(data.value("timeMs"), pendingId ? event.value("utcMs").toLongLong() : now);
        qint64 end = trip.value("endedMs").toLongLong();
        require(start >= trip.value("startedMs").toLongLong() && start <= now && (!end || start <= end),
                QStringLiteral("Время завоза должно быть в пределах рыбалки и не позднее текущего времени."));
        if (!feed) {
            // Insert chronologically even if a past SD event was confirmed out of order.
            // A new drop ends the previous soak but never manufactures a bite.
            const auto prior = one(db_, "SELECT id,startedMs,endedMs,outcome FROM entries WHERE sessionId=?"
                                  " AND rod=? AND startedMs<=? ORDER BY startedMs DESC,id DESC LIMIT 1",
                                  {sessionId, rod, start});
            if (!prior.isEmpty()) {
                const auto until = prior.value("endedMs").toLongLong();
                require(prior.value("startedMs").toLongLong() != start,
                        QStringLiteral("В это время завоз уже записан. Проверьте историю."));
                if (!until || until > start) {
                    require(prior.value("outcome") == "active" || prior.value("outcome") == "later",
                            QStringLiteral("Завоз пересекается с записанным результатом."));
                    run(db_, "UPDATE entries SET outcome='later',endedMs=? WHERE id=?", {start, prior.value("id")});
                }
            }
            const auto next = one(db_, "SELECT min(startedMs) t FROM entries WHERE sessionId=?"
                                 " AND rod=? AND startedMs>?", {sessionId, rod, start}).value("t").toLongLong();
            if (next) end = next;
        }
        const auto current = one(db_, "SELECT id,placeId,side FROM assignments WHERE lake=? AND slot=?"
                                 " AND latE7=? AND lonE7=? AND endedMs=0", {lake, slot, e7(lat), e7(lon)});
        const auto selected = data.value("placeId").toInt();
        const auto placeId = place(lake, lat, lon, selected ? selected : current.value("placeId").toInt(),
                                   data.value("name").toString());
        if (!pendingId && !trip.value("endedMs").toLongLong() && selected && !current.isEmpty()
                && selected != current.value("placeId").toInt()) {
            run(db_, "UPDATE assignments SET endedMs=? WHERE id=?", {now, current.value("id")});
            run(db_, "INSERT INTO assignments(lake,slot,placeId,latE7,lonE7,side,startedMs) VALUES(?,?,?,?,?,?,?)",
                {lake, slot, placeId, e7(lat), e7(lon), current.value("side"), now});
        }
        run(db_, "INSERT INTO entries(sessionId,placeId,eventId,slot,rod,latE7,lonE7,actualLatE7,"
                 " actualLonE7,startedMs,endedMs,outcome,note,extra) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {sessionId, placeId, pendingId ? QVariant(pendingId) : QVariant(), slot, rod, e7(lat), e7(lon),
             actualLat, actualLon, start, feed ? start : end, feed ? "feed" : end ? "later" : "active",
             textField(data.value("note")), json(data.value("extra").toMap())});
        if (pendingId)
            run(db_, "UPDATE events SET state='confirmed' WHERE id=?", {pendingId});
    });
}

bool FishingJournal::result(int entryId, const QVariantMap &data)
{
    if (!data.contains("outcome")) return fail(QStringLiteral("Выберите результат."));
    return edit(entryId, data);
}

bool FishingJournal::edit(int entryId, const QVariantMap &data)
{
    return apply([&] {
        const auto item = one(db_, "SELECT e.*,s.lake,s.startedMs tripStart,s.endedMs tripEnd"
                              " FROM entries e JOIN sessions s ON s.id=e.sessionId WHERE e.id=?", {entryId});
        require(!item.isEmpty(), QStringLiteral("Завоз не найден."));
        const auto old = item.value("outcome").toString();
        const auto outcome = data.value("outcome", old).toString();
        const bool fish = outcome == "carp" || outcome == "other";
        const bool feed = old == "feed";
        const bool active = outcome == "active";
        require(feed ? outcome == "feed" : (fish || outcome == "miss" || outcome == "lost" ||
                    outcome == "blank" || outcome == "later" || (active && old == "active")),
                QStringLiteral("Проверьте тип результата."));
        const auto now = nowMs();
        const auto start = timestamp(data.value("startedMs"), item.value("startedMs").toLongLong());
        const auto previousEnd = item.value("endedMs").toLongLong();
        const auto end = feed ? start : active ? 0 : timestamp(data.value("timeMs"),
                                                      previousEnd ? previousEnd : now);
        const auto tripEnd = item.value("tripEnd").toLongLong();
        require(start >= item.value("tripStart").toLongLong() && start <= now
                && (!end || (end >= start && end <= now)) && (!tripEnd || (end && end <= tripEnd)),
                QStringLiteral("Укажите время в пределах рыбалки. Поклёвка должна быть после завоза."));
        if (!feed) {
            const auto overlap = one(db_, "SELECT id FROM entries WHERE sessionId=? AND rod=? AND id<>?"
                                     " AND (startedMs=? OR ((endedMs=0 OR endedMs>?) AND (?=0 OR startedMs<?))) LIMIT 1",
                                     {item.value("sessionId"), item.value("rod"), entryId, start, start, end, end});
            require(overlap.isEmpty(), QStringLiteral("Время пересекается с другим завозом этого удилища."));
        }
        const int placeId = data.value("placeId", item.value("placeId")).toInt();
        require(placeId > 0 && !one(db_, "SELECT id FROM places WHERE id=? AND lake=?",
                {placeId, item.value("lake")}).isEmpty(), QStringLiteral("Выберите место этого озера."));
        QVariant weight;
        if (fish) {
            bool ok = false;
            const auto kg = data.value("weightKg", item.value("weightKg").toDouble()).toDouble(&ok);
            require(ok && std::isfinite(kg) && kg >= 0, QStringLiteral("Проверьте вес рыбы в кг."));
            if (kg > 0) weight = kg;
        }
        const auto species = outcome == "other" ? textField(data.value("species", item.value("species")))
                                                 : QStringLiteral("");
        run(db_, "UPDATE entries SET placeId=?,startedMs=?,endedMs=?,outcome=?,weightKg=?,"
                 " species=?,note=?,extra=? WHERE id=?",
            {placeId, start, end, outcome, weight, species, textField(data.value("note", item.value("note"))),
             data.contains("extra") ? json(data.value("extra").toMap()) : item.value("extra"), entryId});
    });
}

bool FishingJournal::exportCsv(const QUrl &file)
{
    if (!db_.isOpen()) return fail(QStringLiteral("Журнал недоступен."));
    const auto path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    if (path.isEmpty() || (!file.isLocalFile() && file.scheme() != "content"))
        return fail(QStringLiteral("Выберите файл CSV."));
    QSaveFile local(path);
    QFile android(path);
    // Android document providers do not support atomic rename of a temporary sibling.
    QFileDevice &output = file.isLocalFile() ? static_cast<QFileDevice &>(local) : static_cast<QFileDevice &>(android);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(output.errorString());
    auto write = [&](const QByteArray &line) { return output.write(line) == line.size(); };
    auto quoted = [](QString value) {
        const auto trimmed = value.trimmed();
        if (!trimmed.isEmpty() && QStringLiteral("=+-@").contains(trimmed.front())) value.prepend(QChar(0x27));
        return '"' + value.replace('"', "\"\"").toUtf8() + '"';
    };
    auto coord = [](const QVariant &v) { return v.isNull() ? QByteArray() : QByteArray::number(v.toDouble(), 'f', 7); };
    if (!write("session_id,session_title,lake,entry_id,rod,slot,place_id,place_name,latitude,longitude,"
               "actual_latitude,actual_longitude,start_utc_ms,end_utc_ms,outcome,weight_kg,species,note,"
               "source,media_id,event_no,telemetry_json,extra_json\r\n")) return fail(output.errorString());
    QHash<int, QString> titles;
    for (const auto &v : sessions_) {
        const auto s = v.toMap();
        titles.insert(s.value("id").toInt(), s.value("title").toString());
    }
    for (const auto &v : entries_) {
        const auto m = v.toMap();
        auto value = [&](const char *name) { return m.value(name).toString().toUtf8(); };
        const QList<QByteArray> fields{
            value("sessionId"), quoted(titles.value(m.value("sessionId").toInt())), value("lake"), value("id"),
            value("rod"), value("slot"), value("placeId"), quoted(m.value("name").toString()),
            coord(m.value("lat")), coord(m.value("lon")), coord(m.value("actualLat")), coord(m.value("actualLon")),
            value("startedMs"), m.value("endedMs").toLongLong() ? value("endedMs") : QByteArray(), value("outcome"),
            m.value("weightKg").toDouble() > 0 ? value("weightKg") : QByteArray(),
            quoted(m.value("species").toString()), quoted(m.value("note").toString()), value("source"),
            quoted(m.value("media").toString()), value("number"),
            quoted(json(m.value("telemetry").toMap())), quoted(json(m.value("extra").toMap()))};
        if (!write(fields.join(',') + "\r\n")) return fail(output.errorString());
    }
    if (file.isLocalFile() ? !local.commit() : !android.flush()) return fail(output.errorString());
    error_.clear();
    emit changed();
    return true;
}
