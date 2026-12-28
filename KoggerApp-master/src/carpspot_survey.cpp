#include "carpspot_survey.h"
#include "carpspot_acoustics.h"

#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace CarpSpot {
namespace {
constexpr qint64 hourMs = 3600000;
constexpr int maxCells = 8000;
constexpr double missing = std::numeric_limits<double>::quiet_NaN();

bool coordinates(double lat, double lon)
{
    return std::abs(lat) <= 85 && std::abs(lon) <= 180 && (lat != 0 || lon != 0);
}

// Local WGS84 tangent plane for a single small survey sector.
struct Frame {
    double lat, lon, north, east;

    Frame(double latitude, double longitude) : lat(latitude), lon(longitude)
    {
        constexpr double rad = 0.017453292519943295;
        constexpr double e2 = 0.0066943799901413165;
        const double s = std::sin(lat * rad);
        const double v = 1 - e2 * s * s;
        const double n = 6378137.0 * rad / std::sqrt(v);
        north = n * (1 - e2) / v;
        east = n * std::cos(lat * rad);
    }
    double x(double longitude) const { return std::remainder(longitude - lon, 360.) * east; }
    double y(double latitude) const { return (latitude - lat) * north; }
};

using Key = QPair<int, int>;
using Values = QVector<double>;

double quantile(const Values &sorted, double p)
{
    const double position = (sorted.size() - 1) * p;
    const int lo = int(position), hi = int(std::ceil(position));
    return sorted[lo] + (sorted[hi] - sorted[lo]) * (position - lo);
}

double median(Values &values)
{
    std::sort(values.begin(), values.end());
    return quantile(values, .5);
}

struct Fix {
    double x, y, depth, temperature;
    qint64 utc;
};

struct Reading {
    double c = missing;
    qint64 utc = 0;
    double dx = 0, dy = 0;
};

struct Cell {
    Key key;
    QVector<int> indices;
    double depth = missing, agreement = missing;
    double water = missing, waterAge = missing;
    EchoCell echo;
    Reading first, last;
    double delta = missing, uncertainty = missing, deltaAge = missing;
};

// A run of pings in a cell is a single visit. A new visit requires
// leaving its immediate neighbourhood and subsequently returning.
void summarize(Cell &cell, const QVector<Fix> &track, double r, double noise, qint64 at)
{
    Values depths, temperatures, ages, visitDepths, visitTemps, visitTimes;
    double previous = missing;
    int pairs = 0, agree = 0;
    const double x = cell.key.first * r / 2, y = cell.key.second * r / 2;
    int start = cell.indices.first();
    for (int j = 0; j < cell.indices.size(); ++j) {
        const int i = cell.indices[j];
        const Fix &f = track[i];
        depths.append(f.depth);
        visitDepths.append(f.depth);
        if (f.utc >= 946684800000LL && f.utc <= at && at - f.utc <= 6 * hourMs &&
            f.temperature >= 0 && f.temperature <= 45) {
            temperatures.append(f.temperature);
            ages.append(double(at - f.utc) / hourMs);
            if (at - f.utc < 3 * hourMs) {
                visitTemps.append(f.temperature);
                visitTimes.append(double(f.utc));
            }
        }

        const bool last = j + 1 == cell.indices.size();
        if (!last) {
            const int next = cell.indices[j + 1];
            bool left = false;
            for (int k = i + 1; k < next; ++k) {
                if (std::hypot(track[k].x - x, track[k].y - y) >= r) {
                    left = true;
                    break;
                }
            }
            if (!left) continue;
        }

        const double z = median(visitDepths);
        if (std::isfinite(previous)) {
            ++pairs;
            if (std::abs(z - previous) <= std::max(.10, 2 * noise)) ++agree;
        }
        previous = z;
        visitDepths.clear();

        if (!visitTemps.isEmpty()) {
            Reading reading{median(visitTemps), qint64(median(visitTimes))};
            if (start > 0 && i + 1 < track.size()) {
                const auto &a = track[start - 1], &b = track[i + 1];
                const double dx = b.x - a.x, dy = b.y - a.y;
                const double length = std::hypot(dx, dy);
                if (length >= r / 2 && std::hypot(a.x - x, a.y - y) <= 2 * r &&
                    std::hypot(b.x - x, b.y - y) <= 2 * r) {
                    reading.dx = dx / length;
                    reading.dy = dy / length;
                }
            }
            if (!cell.first.utc) cell.first = reading;
            cell.last = reading;
            visitTemps.clear();
            visitTimes.clear();
        }
        if (!last) start = cell.indices[j + 1];
    }
    cell.depth = median(depths);
    if (pairs) cell.agreement = double(agree) / pairs;
    if (!temperatures.isEmpty()) {
        cell.water = median(temperatures);
        cell.waterAge = median(ages);
    }
}

// Use only bracketed observations on opposing passes. A repeated reference
// cell with the longest time span supplies the linear drift. Re-centering by
// the sector median removes the reference cell's own spatial temperature bias.
QVariantMap temperatures(QVector<Cell> &cells, qint64 at)
{
    Values water, ages;
    Reading begin, end;
    for (const Cell &c : cells) {
        if (!std::isfinite(c.water)) continue;
        water.append(c.water);
        ages.append(c.waterAge);
        if (c.last.utc - c.first.utc > end.utc - begin.utc &&
            std::abs(c.last.c - c.first.c) <= 3.) {
            begin = c.first;
            end = c.last;
        }
    }
    if (water.size() < 3) return {};
    const double center = median(water);
    if (quantile(water, .9) - quantile(water, .1) > 5) return {};
    const QVariantMap source{{"c", center}, {"quality", .7}, {"age_h", median(ages)}};
    if (end.utc - begin.utc < 60000) return source;
    const auto anomaly = [&](const Reading &reading) {
        const double t = double(reading.utc - begin.utc) / (end.utc - begin.utc);
        return reading.c - (begin.c + t * (end.c - begin.c));
    };
    Values contrasts;
    for (auto &c : cells) {
        const auto &a = c.first, &b = c.last;
        if (a.utc < begin.utc || b.utc > end.utc || b.utc <= a.utc ||
            a.dx * b.dx + a.dy * b.dy > -.5) continue;
        const double first = anomaly(a), last = anomaly(b);
        c.uncertainty = std::max(.25, std::abs(first - last));
        c.delta = (first + last) / 2;
        c.deltaAge = double(at - a.utc) / hourMs;
        contrasts.append(c.delta);
    }
    if (!contrasts.isEmpty()) {
        const double base = median(contrasts);
        for (auto &c : cells)
            if (std::isfinite(c.delta)) c.delta -= base;
    }
    return source;
}

struct Zone {
    int expected = 0, quadrants = 0, revisited = 0;
    double agreement = 0;
    Values depths;
    QVector<const EchoCell *> echoes;

    void add(const Cell &cell, double dx, double dy)
    {
        depths.append(cell.depth);
        echoes.append(&cell.echo);
        if (std::abs(dx) > 1e-7 && std::abs(dy) > 1e-7)
            quadrants |= 1 << ((dx > 0 ? 1 : 0) + (dy > 0 ? 2 : 0));
        if (std::isfinite(cell.agreement)) {
            ++revisited;
            agreement += cell.agreement;
        }
    }
    double coverage() const { return double(depths.size()) / expected; }
    double quality() const
    {
        // Sparse revisits cannot by themselves certify the whole neighbourhood.
        const double estimate = revisited ? agreement / revisited : .7;
        if (quadrants != 15) return std::min(.5, estimate);
        return revisited >= 3 ? estimate : std::min(.7, estimate);
    }
};

struct Grid {
    double step;
    QVector<Fix> track;
    QVector<Cell> cells;
    QHash<Key, int> lookup;

    Key key(double x, double y) const { return {qRound(x / step), qRound(y / step)}; }

    bool add(const Fix &f)
    {
        const Key k = key(f.x, f.y);
        auto it = lookup.constFind(k);
        int index;
        if (it == lookup.cend()) {
            if (cells.size() >= maxCells) return false;
            index = cells.size();
            lookup.insert(k, index);
            Cell cell;
            cell.key = k;
            cells.append(cell);
        } else {
            index = it.value();
        }
        cells[index].indices.append(track.size());
        track.append(f);
        return true;
    }

    QVariantMap patch(double x, double y) const
    {
        const Key center = key(x, y);
        Zone core, ring;
        Values deltas, errors, ages;
        double nearest = std::numeric_limits<double>::infinity();
        // Count all grid centres, even outside the track's bounding box.
        // No shoreline mask is available to exclude unmeasured land.
        for (int i = center.first - 6; i <= center.first + 6; ++i) {
            for (int j = center.second - 6; j <= center.second + 6; ++j) {
                const double dx = i - x / step, dy = j - y / step;
                const double d2 = dx * dx + dy * dy;
                if (d2 > 36 + 1e-7) continue;
                const bool inside = d2 <= 4 + 1e-7;
                auto &zone = inside ? core : ring;
                ++zone.expected;
                const auto it = lookup.constFind({i, j});
                if (it == lookup.cend()) continue;
                const Cell &cell = cells[it.value()];
                zone.add(cell, dx, dy);
                if (!inside) continue;
                for (int index : cell.indices) {
                    const auto &f = track[index];
                    nearest = std::min(nearest, std::hypot(f.x - x, f.y - y));
                }
                if (std::isfinite(cell.delta)) {
                    deltas.append(cell.delta);
                    errors.append(cell.uncertainty);
                    ages.append(cell.deltaAge);
                }
            }
        }
        if (core.depths.isEmpty() || ring.depths.isEmpty()) return {};
        const double coverage = std::min(core.coverage(), ring.coverage());
        const double quality = std::min(core.quality(), ring.quality());
        const double depth = median(core.depths);
        std::sort(ring.depths.begin(), ring.depths.end());
        QVariantMap point{
            {"x_m", x}, {"y_m", y}, {"depth_m", depth},
            {"ring_p10_m", quantile(ring.depths, .1)}, {"ring_p90_m", quantile(ring.depths, .9)},
            {"span_m", quantile(core.depths, .9) - quantile(core.depths, .1)},
            {"coverage", coverage}, {"depth_q", quality}, {"access", "unknown"},
            // Sampling offset only. GPS/drop uncertainty must inform the user's radius.
            {"error_m", nearest}
        };
        attachEcho(point, core.echoes, ring.echoes);
        if (deltas.size() >= 3) {
            const double delta = median(deltas);
            std::sort(errors.begin(), errors.end());
            if (std::abs(delta) <= 45 && errors.last() <= 45)
                point["thermal"] = QVariantMap{{"delta_c", delta}, {"error_c", quantile(errors, .9)},
                    {"quality", .7 * deltas.size() / core.expected}, {"age_h", median(ages)}};
        }
        return point;
    }
};
} // namespace

QVariantMap survey(const QVector<Sample> &samples, const QVariantList &targets,
                   double radiusM, double noiseM, qint64 atMs, QString *error)
{
    if (error) error->clear();
    const auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QVariantMap{};
    };
    if (!(radiusM >= 1 && radiusM <= 50 && noiseM >= 0 && noiseM <= 10))
        return fail(QStringLiteral("Укажите радиус 1–50 м и шум глубины 0–10 м."));
    if (samples.size() > 60000 || targets.size() > 1024)
        return fail(QStringLiteral("Слишком много данных. Выберите меньший сектор промера."));
    const auto valid = [](const Sample &s) {
        return coordinates(s.lat, s.lon) && s.depthM >= .01 && s.depthM <= 100;
    };
    const auto start = std::find_if(samples.cbegin(), samples.cend(), valid);
    if (start == samples.cend())
        return fail(QStringLiteral("Нет достоверных глубин с координатами GPS."));
    const Frame frame(start->lat, start->lon);
    Grid grid;
    grid.step = radiusM / 2;
    grid.track.reserve(samples.size());
    QVector<EchoReading> readings;
    readings.reserve(samples.size());
    QHash<QString,int> modes;
    int profiles = 0, usable = 0, paired = 0;
    for (const auto &s : samples) {
        if (!valid(s)) continue;
        const double x = frame.x(s.lon), y = frame.y(s.lat);
        if (std::hypot(x, y) > 10000)
            return fail(QStringLiteral("Координаты промера разнесены более чем на 10 км. Выберите один сектор."));
        if (!grid.add({x, y, s.depthM, s.temperatureC, s.utcMs}))
            return fail(QStringLiteral("Слишком много ячеек промера. Увеличьте радиус или сократите сектор."));
        EchoReading r{};
        if (!s.echo.codes.isEmpty() || s.echo.damaged) {
            ++profiles;
            const auto key = QString::number(s.echo.frequencyKhz) + "/" + s.echo.mode;
            if (!modes.contains(key)) modes.insert(key, modes.size()+1);
            r.mode = modes.value(key);
            r.frequency = s.echo.frequencyKhz;
            r.features = analyzeEcho(s.echo, s.depthM);
            if (!r.features.ambiguous) {
                ++usable;
                if (r.features.secondContrast > 0) ++paired;
            }
        }
        readings.append(r);
    }
    Values depths;
    for (auto &cell : grid.cells) {
        summarize(cell, grid.track, radiusM, noiseM, atMs);
        cell.echo = summarizeEcho(readings, cell.indices, cell.depth);
        depths.append(cell.depth);
    }
    const auto water = temperatures(grid.cells, atMs);
    QVariantList points;
    QSet<QString> ids;
    QSet<QPair<qint64, qint64>> positions;
    bool supported = false;
    const auto append = [&](const QString &id, double lat, double lon, double x, double y,
                            const QVariantMap &target) {
        if (id.isEmpty() || ids.contains(id) || !coordinates(lat, lon) || std::hypot(x, y) > 10200)
            return;
        // About one millimetre. Nearby but distinct named places retain their coordinates.
        const auto position = qMakePair(qRound64(lat * 1e8), qRound64((lon == 180 ? -180 : lon) * 1e8));
        if (positions.contains(position)) return;
        auto point = grid.patch(x, y);
        if (point.isEmpty()) return;
        point["id"] = id;
        point["lat"] = lat;
        point["lon"] = lon;
        for (const auto key : {"placeId", "slot", "name"})
            if (target.contains(key)) point[key] = target.value(key);
        if (point.value("coverage").toDouble() >= .6 && point.value("depth_q").toDouble() >= .6)
            supported = true;
        points.append(point);
        ids.insert(id);
        positions.insert(position);
    };
    for (const auto &v : targets) {
        const auto target = v.toMap();
        bool latOk, lonOk;
        const double lat = target.value("lat").toDouble(&latOk), lon = target.value("lon").toDouble(&lonOk);
        if (!latOk || !lonOk || !coordinates(lat, lon)) continue;
        append(target.value("id").toString(), lat, lon, frame.x(lon), frame.y(lat), target);
    }
    QVariantList measured;
    measured.reserve(grid.cells.size());
    for (const auto &cell : std::as_const(grid.cells)) {
        const double x = cell.key.first * grid.step, y = cell.key.second * grid.step;
        const double lat = frame.lat + y / frame.north, lon = std::remainder(frame.lon + x / frame.east, 360.);
        measured.append(mapCell(cell.echo, lat, lon));
        auto id = QStringLiteral("grid:%1:%2").arg(lat, 0, 'f', 8).arg(lon, 0, 'f', 8);
        while (ids.contains(id)) id.prepend(QLatin1Char('_'));
        append(id, lat, lon, x, y, {});
    }
    if (points.isEmpty())
        return fail(QStringLiteral("Нет измерений и в центре, и в кольце. Выполните дополнительные проходы."));
    std::sort(depths.begin(), depths.end());
    const double low = quantile(depths, .1), high = quantile(depths, .9);
    QVariantMap result{{"radius_m", radiusM}, {"noise_m", noiseM},
                       {"depth_p10_m", low}, {"depth_p90_m", high},
                       {"reference_q", supported && high - low > 2 * noiseM ? .5 : 0.},
                       {"origin_lat", frame.lat}, {"origin_lon", frame.lon},
                       {"points", points}};
    result["measured"] = measured;
    result["echoStats"] = QVariantMap{{"profiles",profiles},{"valid",usable},{"paired",paired},
                                      {"modes",modes.size()},{"version",1}};
    if (!water.isEmpty()) result["water"] = water;
    return result;
}
}
