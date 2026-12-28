#include "carpspot_model.h"

#include <QHash>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>

namespace {
double clip(double x, double lower = 0.) { return std::clamp(x, lower, 1.); }

bool numeric(const QVariant &v)
{
    switch (v.typeId()) {
    case QMetaType::Float: case QMetaType::Double:
    case QMetaType::Int: case QMetaType::UInt:
    case QMetaType::LongLong: case QMetaType::ULongLong:
    case QMetaType::Short: case QMetaType::UShort:
    case QMetaType::Long: case QMetaType::ULong:
    case QMetaType::SChar: case QMetaType::UChar:
        return !v.isNull() && std::isfinite(v.toDouble());
    default:
        return false; // In particular, do not convert strings, booleans or missing fields to 0.
    }
}

double read(const QVariantMap &m, const QString &key, double lo = 0., double hi = 1.)
{
    const auto v = m.value(key);
    if (!numeric(v) || v.toDouble() < lo || v.toDouble() > hi)
        throw QStringLiteral("Поле %1 должно быть числом от %2 до %3.").arg(key).arg(lo).arg(hi);
    return v.toDouble();
}

qint64 integer(const QVariantMap &m, const QString &key, double lo = 1., double hi = 9007199254740991.)
{
    const double n = read(m, key, lo, hi);
    if (std::trunc(n) != n) throw QStringLiteral("В поле %1 ожидается целое число.").arg(key);
    return qint64(n);
}

QVariantMap optionalMap(const QVariantMap &m, const QString &key)
{
    const QVariant v = m.value(key);
    if (v.isNull()) return {};
    if (v.typeId() != QMetaType::QVariantMap || v.toMap().isEmpty())
        throw QStringLiteral("Неверные данные в поле %1.").arg(key);
    return v.toMap();
}

double freshness(const QVariantMap &source, double lifetime)
{
    if (source.isEmpty()) return 0.;
    return read(source, "quality") * clip(1 - read(source, "age_h", 0, 1e6) / lifetime);
}

struct Knot { double x, y; };

template<size_t N>
double interpolate(double x, const Knot (&knots)[N])
{
    for (size_t i = 1; i < N; ++i) {
        const auto &a = knots[i-1], &b = knots[i];
        if (x <= b.x) return a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x);
    }
    return knots[N-1].y;
}

struct Context {
    double radius, noise, p10, spread, target, qDepth, qt, qw;
    double wind = 0, airContrast = 0, sensitivity = 0;
    std::optional<double> flow, temperature;
    QVariantMap ages;
};

Context context(const QVariantMap &survey)
{
    constexpr Knot seasons[] = {{1,.68}, {45,.68}, {120,.25}, {205,.46},
                                {295,.60}, {350,.68}, {366,.68}};
    Context c{};
    c.radius = read(survey, "radius_m", 1, 50);
    c.noise = read(survey, "noise_m", 0, 10);
    c.p10 = read(survey, "depth_p10_m", 0, 100);
    c.spread = read(survey, "depth_p90_m", c.p10, 100) - c.p10;
    const auto reference = read(survey, "reference_q") * clip((c.spread - 2*c.noise) / .6);
    c.target = interpolate(read(survey, "day", 1, 366), seasons);
    const auto sun = clip(read(survey, "solar_deg", -90, 90) / 35);
    const auto water = optionalMap(survey, "water"), weather = optionalMap(survey, "weather");
    c.qt = freshness(water, 6);
    c.qw = freshness(weather, 6);
    c.ages = {{"water", water.value("age_h")}, {"weather", weather.value("age_h")}};
    c.qDepth = reference * (.7 + .3 * c.qt);
    if (water.isEmpty()) return c;
    const double t = read(water, "c", 0, 45);
    if (!c.qt) return c; // Neither history nor the local model may use stale water.
    c.temperature = t;
    double cloud = .5;
    if (!weather.value("cloud").isNull()) cloud += c.qw * (read(weather, "cloud") - .5);
    const auto cold = clip((14 - t) / 8), heat = clip((t - 24) / 6), warming = clip((20 - t) / 8);
    c.target += c.qt * (cold * (.68 - c.target) + .08 * sun * (1 - cloud) * (heat - warming));
    c.sensitivity = clip((22 - t) / 6, -1);
    if (c.qw && !weather.value("wind").isNull()) {
        const auto w = optionalMap(weather, "wind");
        c.flow = std::fmod(read(w, "from_deg", 0, 360) + 180, 360);
        c.wind = clip(read(w, "speed_ms", 0, 100) / 5) * read(w, "persistence");
        c.airContrast = clip((read(w, "air_c", -60, 60) - t) / 4, -1);
    }
    return c;
}

struct Channel { double value = .5, quality = 0; };

Channel climate(const QVariantMap &p, const QVariantMap &thermal, const Context &c)
{
    const double measuredQ = freshness(thermal, 3);
    double measured = 0, proxyQ = 0;
    if (measuredQ) {
        const double delta = read(thermal, "delta_c", -45, 45);
        measured = std::copysign(clip((std::abs(delta) - read(thermal, "error_c", 0, 45)) / 1.25), delta);
    }
    if (c.flow && !p.value("bank").isNull()) {
        const auto bank = optionalMap(p, "bank");
        const auto angle = qDegreesToRadians(*c.flow - read(bank, "toward_deg", 0, 360));
        const double exposure = std::max(0., std::cos(angle)) * std::exp(-read(bank, "distance_m", 0, 1e5)/20)
                              * clip(read(bank, "fetch_m", 0, 1e5)/80);
        proxyQ = (1 - measuredQ) * .6 * c.qw * read(bank, "quality") * c.wind * exposure;
    }
    const auto q = measuredQ + proxyQ;
    const auto signal = c.sensitivity * (measuredQ * measured + proxyQ * c.airContrast);
    return {q ? .5 + .5 * signal / q : .5, c.qt * q};
}

// Match tools/carpspot/history.py defaults. Work only with the explicit lake + place pair.
struct History {
    int sessions = 0, bites = 0, carp = 0;
    double hours = 0, weight = 0, signal = 0;
};

struct Interval {
    qint64 session, rod, start, end;
    bool caught;
    double quality;
};

History history(const QVariantList &entries, qint64 atMs, std::optional<double> temperature)
{
    if (entries.isEmpty()) return {};
    QHash<qint64, QVariantMap> seen;
    QList<Interval> intervals;
    History h;
    for (const auto &v : entries) {
        const auto e = v.toMap();
        const auto outcome = e.value("outcome").toString();
        if (outcome == "active" || outcome == "later" || outcome == "feed") continue;
        if (outcome != "carp" && outcome != "other" && outcome != "lost"
                && outcome != "miss" && outcome != "blank")
            throw QStringLiteral("В журнале неизвестный итог завоза.");
        const auto start = integer(e, "startedMs"), end = integer(e, "endedMs");
        if (end >= atMs || start == end) continue;
        if (end < start) throw QStringLiteral("В журнале время результата раньше завоза.");
        const auto id = integer(e, "id");
        const auto previous = seen.constFind(id);
        if (previous != seen.cend()) {
            if (previous.value() != e) throw QStringLiteral("В журнале две версии записи %1.").arg(id);
            continue;
        }
        seen.insert(id, e);
        double q = std::exp2(-double(atMs - end) / 86400000 / 180.);
        if (temperature) {
            const auto telemetry = e.value("telemetry").toMap();
            const auto temp = telemetry.value("waterC"), stamp = telemetry.value("waterCAtMs");
            const auto t = temp.toDouble(), ms = stamp.toDouble();
            const bool aligned = stamp.isNull() || (numeric(stamp) && ms == std::trunc(ms)
                              && ms < atMs && std::abs(ms - start) <= 5000);
            const auto deviation = (t - *temperature) / 4.;
            q *= numeric(temp) && t >= 0 && t <= 45 && aligned ? std::exp(-.5 * deviation * deviation) : .6;
        }
        intervals.append(Interval{integer(e, "sessionId"), integer(e, "rod"), start, end, outcome == "carp", q});
        h.bites += outcome != "blank";
        h.carp += outcome == "carp";
    }
    std::sort(intervals.begin(), intervals.end(), [](const Interval &a, const Interval &b) {
        return std::tie(a.session, a.rod, a.start) < std::tie(b.session, b.rod, b.start);
    });
    double effective = 0, carp = 0, equivalent = 0;
    for (qsizetype i = 0; i < intervals.size();) {
        const auto session = intervals[i].session;
        double hours = 0, weighted = 0, catches = 0;
        qint64 rod = 0, lastEnd = 0;
        while (i < intervals.size() && intervals[i].session == session) {
            const auto &e = intervals[i++];
            if (e.rod == rod && e.start < lastEnd)
                throw QStringLiteral("В рыбалке %1 пересекаются завозы удилища %2.").arg(session).arg(rod);
            lastEnd = e.end;
            rod = e.rod;
            const double duration = double(e.end - e.start) / 3600000;
            hours += duration;
            weighted += e.quality * duration;
            if (e.caught) catches += e.quality;
        }
        const auto scale = std::min(1., 24 / hours);
        effective += scale * weighted;
        carp += scale * catches;
        equivalent += weighted / std::max(8., hours);
        h.hours += hours;
        ++h.sessions;
    }
    constexpr Knot limits[] = {{0,0}, {1,.1}, {3,.25}, {5,.40}, {10,.60}};
    h.weight = interpolate(std::min(equivalent, double(h.sessions)), limits);
    const double expected = .1 * effective;
    h.signal = (carp - expected) / (carp + expected + .1*12);
    return h;
}

constexpr std::array<double, 5> weights{30, 20, 20, 20, 10};
constexpr const char *names[] = {"relief", "bottom", "vegetation", "depth", "climate"};

struct Row {
    QVariantMap data;
    QString id;
    double x, y, finalScore, support = 0, finalLow, finalHigh;
    std::array<double, weights.size()> adjustedTerms;
    QVariantList flags;
};

Row score(const QVariantMap &point, const Context &c, const History &h)
{
    Row row{};
    row.data = point;
    row.id = point.value("id").toString();
    row.x = read(point, "x_m", -1e5, 1e5);
    row.y = read(point, "y_m", -1e5, 1e5);
    const auto z = read(point, "depth_m", .01, 100);
    const auto lo = read(point, "ring_p10_m", 0, 100);
    const auto hi = read(point, "ring_p90_m", lo, 100);
    const auto q = std::min(read(point, "coverage"), read(point, "depth_q"));
    const auto access = point.value("access").toString();
    if (access != "clear" && access != "unknown" && access != "blocked")
        throw QStringLiteral("Поле access должно быть clear, unknown или blocked.");
    if (access != "clear") row.flags.append(access);
    const auto error = read(point, "error_m", 0, 1e5);
    if (q < .6 || error > c.radius) row.flags.append("rescan");

    std::array<Channel, weights.size()> channels{};
    const auto change = std::max(z - lo, hi - z);
    const auto flat = 1 - clip((read(point, "span_m", 0, 100) - c.noise - .05*c.radius) / (.18*c.radius));
    channels[0] = {clip((change - c.noise) / std::max(.4, .16*c.radius)) * (.35 + .65*flat), q};
    const auto bottom = optionalMap(point, "bottom");
    if (!bottom.isEmpty()) {
        const auto center = read(bottom, "center"), low = read(bottom, "p10");
        const auto contrast = std::max(center - low, read(bottom, "p90", low) - center);
        channels[1] = {clip((contrast - .1) / .5), q * read(bottom, "quality")};
    }
    const auto vegetation = optionalMap(point, "vegetation");
    if (!vegetation.isEmpty()) {
        const auto core = read(vegetation, "core"), quality = read(vegetation, "quality");
        channels[2] = {(1 - core) * clip(read(vegetation, "ring") / .5), q * quality};
        if (core >= .6 && quality >= .6) row.flags.append("check_rig");
    }
    const auto relative = c.qDepth ? (z - c.p10) / c.spread : .5;
    const auto deviation = (relative - c.target) / .32;
    channels[3] = {std::exp(-.5 * deviation * deviation), q * c.qDepth};
    const auto thermal = optionalMap(point, "thermal");
    channels[4] = climate(point, thermal, c);

    // For fixed history the blended score is affine in the original score.
    // Allocate its constant offset proportionally for renormalized weight trials.
    const auto slope = 1 - h.weight * std::abs(h.signal);
    const auto offset = 100 * h.weight * std::max(0., h.signal);
    QVariantMap terms, evidence;
    double base = 0, low = 0;
    for (size_t i = 0; i < channels.size(); ++i) {
        const double observed = weights[i] * channels[i].quality;
        const double known = observed * channels[i].value;
        const double term = known + (i == 4 ? (weights[i] - observed) / 2 : 0);
        row.support += observed;
        low += known;
        base += term;
        evidence.insert(names[i], observed);
        terms.insert(names[i], term);
        row.adjustedTerms[i] = slope * term + offset * weights[i] / 100;
    }
    const auto high = low + (100 - row.support);
    const auto adjusted = base + h.signal * (h.signal > 0 ? 100 - base : base);
    row.finalScore = base + h.weight * (adjusted - base);
    row.finalLow = slope * low + offset;
    row.finalHigh = slope * high + offset;
    row.data.insert(QVariantMap{
        {"terms", terms}, {"evidence", evidence}, {"thermal_age_h", thermal.value("age_h")},
        {"score", base}, {"support", row.support}, {"low", low}, {"high", high},
        {"historyWeight", h.weight}, {"historyScore", adjusted}, {"historyHours", h.hours},
        {"historySessions", h.sessions}, {"historyBites", h.bites}, {"historyCarp", h.carp},
        {"finalScore", row.finalScore}, {"finalLow", row.finalLow}, {"finalHigh", row.finalHigh}});
    return row;
}
} // namespace

QVariantMap CarpSpot::rank(const QVariantMap &survey, const QVariantList &entries, int lake,
                           qint64 atMs, QString *error)
{
    if (error) error->clear();
    QString current;
    try {
        if (lake < -1 || lake > 9 || atMs <= 0)
            throw QStringLiteral("Проверьте озеро и время прогноза.");
        const auto c = context(survey);
        const auto points = survey.value("points").toList();
        if (points.isEmpty()) throw QStringLiteral("Для расчёта нужны точки промера.");

        QHash<int, QVariantList> byPlace;
        QHash<int, History> histories;
        if (lake >= 0) {
            for (const auto &v : entries) {
                const auto e = v.toMap();
                const auto water = e.value("lake"), place = e.value("placeId");
                if (!numeric(water) || water.toDouble() != lake || !numeric(place)) continue;
                const int id = place.toInt();
                if (id > 0 && id == place.toDouble()) byPlace[id].append(v);
            }
        }

        QList<Row> rows;
        rows.reserve(points.size());
        QSet<QString> ids;
        for (const auto &v : points) {
            const auto p = v.toMap();
            const auto id = p.value("id");
            current = id.toString();
            if (id.typeId() != QMetaType::QString || current.isEmpty())
                throw QStringLiteral("У каждой точки должен быть непустой строковый идентификатор.");
            if (ids.contains(current)) throw QStringLiteral("Повторяется идентификатор точки.");
            ids.insert(current);
            if (p.contains("lat")) read(p, "lat", -90, 90);
            if (p.contains("lon")) read(p, "lon", -180, 180);
            const auto place = p.contains("placeId")
                    ? int(integer(p, "placeId", 0., std::numeric_limits<int>::max())) : 0;
            if (!histories.contains(place))
                histories.insert(place, history(byPlace.value(place), atMs, c.temperature));
            rows.append(score(p, c, histories.value(place)));
        }
        std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
            if (a.finalScore != b.finalScore) return a.finalScore > b.finalScore;
            if (a.support != b.support) return a.support > b.support;
            return a.id.toUtf8() < b.id.toUtf8();
        });

        // Check only adjacent cells, always testing the exact distance. At 2r both survive.
        const double diameter = 2 * c.radius;
        QHash<QPair<int, int>, QList<const Row *>> cells;
        const Row *leader = nullptr;
        QVariantList order, overlap, sensitive, output;
        for (auto &row : rows) {
            if (row.flags.isEmpty()) {
                const int x = int(std::floor(row.x / diameter)), y = int(std::floor(row.y / diameter));
                bool close = false;
                for (int i = x-1; i <= x+1 && !close; ++i) {
                    for (int j = y-1; j <= y+1 && !close; ++j) {
                        const auto neighbors = cells.value({i, j});
                        close = std::any_of(neighbors.cbegin(), neighbors.cend(), [&](const Row *other) {
                            return std::hypot(other->x - row.x, other->y - row.y) < diameter;
                        });
                    }
                }
                if (close) {
                    row.flags.append("near_duplicate");
                } else {
                    cells[{x,y}].append(&row);
                    order.append(row.id);
                    if (!leader) {
                        leader = &row;
                    } else {
                        if (row.finalHigh >= leader->finalLow) overlap.append(row.id);
                        double swing = 0;
                        for (size_t i = 0; i < weights.size(); ++i)
                            swing += std::abs(leader->adjustedTerms[i] - row.adjustedTerms[i]);
                        if (leader->finalScore - row.finalScore <= .25 * swing) sensitive.append(row.id);
                    }
                }
            }
            row.data["flags"] = row.flags;
            output.append(row.data);
        }
        return {{"version", "0.1"}, {"target", c.target}, {"age_h", c.ages}, {"order", order},
                {"overlap", overlap}, {"weight_sensitive", sensitive}, {"rows", output}};
    } catch (const QString &message) {
        if (error) *error = current.isEmpty() ? message : QStringLiteral("Точка %1. %2").arg(current, message);
        return {};
    }
}
