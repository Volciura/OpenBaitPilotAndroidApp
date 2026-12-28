#include "carpspot_acoustics.h"

#include <algorithm>
#include <cmath>

namespace CarpSpot {
namespace {
using Values = QVector<double>;
using Cells = QVector<const EchoCell *>;
constexpr double missing = EchoCell::unknown;

double percentile(Values values, double p = .5)
{
    if (values.isEmpty()) return missing;
    std::sort(values.begin(), values.end());
    const double position = p * (values.size() - 1);
    const int left = int(position);
    return values[left] + (position - left) * (values[int(std::ceil(position))] - values[left]);
}

void put(QVariantMap &out, const QString &key, double value)
{
    if (std::isfinite(value)) out[key] = value;
}

// A code-domain proxy, not acoustic power. The E1-only and paired modes
// use separate references, including when a second return falls below noise.
double strength(double first, double second, bool paired)
{
    return paired ? .55 * first + .45 * second : first;
}
double tolerance(double depth) { return std::max(.25, depth * .12); }

struct Zone {
    int count = 0, valid = 0, profiles = 0;
    Values first, second, lag, tail, width, height, cover, quality, frequencyDeltas;
    int mode = 0, frequency = 0;
    bool mixed = false;

    explicit Zone(const Cells &cells)
    {
        for (auto c : cells) {
            profiles += c->profiles;
            mixed |= c->mixed;
            if (std::isfinite(c->frequencyDeltaCm)) frequencyDeltas << c->frequencyDeltaCm;
            if (!c->valid) continue;
            ++count;
            valid += c->valid;
            if (mode && mode != c->mode) mixed = true;
            mode = c->mode;
            frequency = c->frequency;
            quality << c->quality;
            first << c->first;
            if (std::isfinite(c->widthCm)) width << c->widthCm;
            if (std::isfinite(c->second)) second << c->second;
            if (std::isfinite(c->lagCm)) lag << c->lagCm;
            if (std::isfinite(c->tail)) tail << c->tail;
            if (std::isfinite(c->grass)) cover << c->grass;
            if (c->heightCm > 0) height << c->heightCm;
        }
    }

    double grassFraction() const
    {
        double sum = 0;
        for (double value : cover) sum += value;
        return cover.isEmpty() ? missing : sum / cover.size();
    }
};

Values bareStrengths(const Cells &cells, double refDepth, bool paired)
{
    Values result;
    for (auto c : cells) {
        if (c->grass != 0 || !c->frequency || c->quality < .45 ||
            std::abs(c->depth - refDepth) > tolerance(refDepth) ||
            (paired && !(c->second > 0))) continue;
        result << strength(c->first, c->second, paired);
    }
    return result;
}
} // namespace

EchoCell summarizeEcho(const QVector<EchoReading> &track, const QVector<int> &indices, double depth)
{
    EchoCell cell;
    cell.depth = depth;
    Values first, second, lag, tail, width, height, quality;
    int vegetationKnown = 0;
    // Diagnostic only. Require a consistent setup, clear ground and a
    // repeatable peak for each band within the same spatial cell.
    struct Band {
        int mode = 0;
        bool mixed = false;
        Values peaks;
        void add(const EchoReading &reading) {
            if (mode && mode != reading.mode) mixed = true;
            mode = reading.mode;
            peaks << reading.features.peakM;
        }
        bool stable() const {
            return !mixed && peaks.size() >= 2 && percentile(peaks,.9)-percentile(peaks,.1) <= .06;
        }
    };
    Band lower, upper;
    bool mixed = false;
    for (int i : indices) {
        const auto &r = track.at(i);
        if (!r.mode) continue; // depth-only sample
        ++cell.profiles;
        const auto &e = r.features;
        if (e.ambiguous || !(e.quality > 0) || !(e.peakContrast > 0)) continue;
        if (cell.mode && cell.mode != r.mode) mixed = true;
        cell.mode = r.mode;
        cell.frequency = r.frequency;
        if (e.plantHeightM == 0 && e.quality >= .6) {
            if (r.frequency >= 230 && r.frequency <= 250) lower.add(r);
            if (r.frequency >= 690 && r.frequency <= 720) upper.add(r);
        }
        first << e.peakContrast;
        quality << e.quality;
        if (e.secondContrast > 0 && std::isfinite(e.secondM)) {
            second << e.secondContrast;
            lag << 100 * (e.secondM - 2*e.peakM);
        }
        if (std::isfinite(e.tail)) tail << e.tail;
        if (e.widthM > 0) width << 100 * e.widthM;
        if (std::isfinite(e.plantHeightM)) {
            ++vegetationKnown;
            if (e.plantHeightM > 0) height << 100 * e.plantHeightM;
        }
    }
    cell.mixed = mixed;
    if (lower.stable() && upper.stable())
        cell.frequencyDeltaCm = 100 * (percentile(lower.peaks) - percentile(upper.peaks));
    if (mixed || first.isEmpty() || first.size() * 2 < cell.profiles) return cell;
    cell.valid = first.size();
    cell.quality = percentile(quality) * cell.valid / cell.profiles;
    cell.first = percentile(first);
    cell.tail = percentile(tail);
    cell.widthCm = percentile(width);
    if (second.size()*2 >= cell.valid) {
        cell.second = percentile(second);
        cell.lagCm = percentile(lag);
    }
    // A single ping can be a fish. Do not label it as vegetation or clear ground.
    if (vegetationKnown >= 2 && vegetationKnown * 3 >= 2 * cell.profiles) {
        cell.grass = double(height.size()) / vegetationKnown;
        if (height.size() >= 2) cell.heightCm = percentile(height);
    }
    return cell;
}

QVariantMap mapCell(const EchoCell &c, double lat, double lon)
{
    QVariantMap m{{"lat",lat},{"lon",lon},{"depth",c.depth}};
    if (!c.valid) return m;
    m["mode"] = c.mode;
    m["first"] = c.first;
    put(m, "tail", c.tail);
    put(m, "cover", c.grass);
    if (c.grass == 0 && c.frequency > 0 && c.quality >= .45) {
        m["paired"] = c.second > 0;
        m["signal"] = strength(c.first, c.second, c.second > 0);
    }
    return m;
}

void attachEcho(QVariantMap &point, const Cells &core, const Cells &ring)
{
    const Zone a(core), b(ring);
    if (!a.profiles) return;
    QVariantMap e{{"valid",a.valid},{"profiles",a.profiles}};
    if (a.frequencyDeltas.size() >= 3) {
        e["frequencyDeltaCm"] = percentile(a.frequencyDeltas);
        e["pairedCells"] = a.frequencyDeltas.size();
    }
    if (a.mixed || !a.count) {
        e["state"] = a.mixed ? "mixed" : "uncertain";
        point["echo"] = e;
        return;
    }
    const double depth = point.value("depth_m").toDouble();
    const double q = percentile(a.quality);
    e.insert(QVariantMap{{"mode",a.mode},{"frequency",a.frequency},{"depth",depth},
        {"quality",q},{"first",percentile(a.first)}});
    put(e, "second", percentile(a.second));
    put(e, "lagCm", percentile(a.lag));
    put(e, "tail", percentile(a.tail));
    put(e, "widthCm", percentile(a.width));
    if (a.cover.size() >= 3) {
        e["cover"] = a.grassFraction();
        if (a.height.size() >= 2) put(e, "heightCm", percentile(a.height));
    }
    const bool comparable = !b.mixed && b.mode == a.mode;
    if (comparable && a.cover.size() >= 3 && b.cover.size() >= 6) {
        const double support = std::min(double(a.cover.size()) / core.size(),
                                        double(b.cover.size()) / ring.size());
        const double quality = std::min({.85, q, percentile(b.quality)}) * support;
        if (support >= .6 && quality >= .35) {
            point["vegetation"] = QVariantMap{{"core",a.grassFraction()},
                {"ring",b.grassFraction()},{"quality",quality}};
        }
    }
    // Refuse to calibrate on grass, steep relief, uncertain geometry or a
    // handful of isolated pings. A complete central patch can still be a
    // reference even when its surrounding ring is poorly observed.
    const bool flat = point.value("span_m").toDouble() <= std::max(.12, depth*.06);
    if (flat && a.frequency > 0 && a.grassFraction() <= .1 && q >= .5) {
        const bool paired = a.second.size()*3 >= a.count*2;
        const auto inner = bareStrengths(core, depth, paired);
        if (inner.size() >= 3 && inner.size()*2 >= core.size()) {
            const double spread = percentile(inner,.9) - percentile(inner,.1);
            e["signal"] = percentile(inner);
            e["spread"] = spread;
            e["paired"] = paired;
            e["referenceOk"] = spread <= 35 && inner.size()*3 >= 2*core.size();
            if (comparable) {
                const auto outer = bareStrengths(ring, depth, paired);
                if (outer.size() >= 6 && outer.size()*2 >= ring.size()) {
                    e["ringLow"] = percentile(outer,.1);
                    e["ringHigh"] = percentile(outer,.9);
                    e["groundQ"] = std::min({paired ? .8 : .55, q, percentile(b.quality)})
                        * std::min(double(inner.size())/core.size(), double(outer.size())/ring.size());
                }
            }
        }
    }
    point["echo"] = e;
}

bool EchoCalibration::add(const QVariantMap &e, const QString &label)
{
    if ((label != "soft" && label != "hard") || !e.value("referenceOk").toBool() ||
        !e.contains("signal") || !e.value("mode").toInt() || !(e.value("depth").toDouble() > 0))
        return false;
    auto &list = label == "soft" ? soft_ : hard_;
    list.append(Reference{e.value("mode").toInt(), e.value("paired").toBool(),
        e.value("depth").toDouble(),e.value("signal").toDouble(),e.value("spread").toDouble()});
    return true;
}

double EchoCalibration::hardness(const QVariantMap &e, double *low, double *high) const
{
    if (!e.contains("signal") || soft_.isEmpty() || hard_.isEmpty()) return missing;
    const auto depth = e.value("depth").toDouble();
    const int mode = e.value("mode").toInt();
    const bool paired = e.value("paired").toBool();
    const auto nearest = [&](const QVector<Reference> &list) {
        const Reference *best = nullptr;
        for (const auto &ref : list) {
            const double delta = std::abs(depth - ref.depth);
            if (ref.mode != mode || ref.paired != paired || delta > tolerance(depth)) continue;
            if (!best || delta < std::abs(depth - best->depth)) best = &ref;
        }
        return best;
    };
    const auto soft = nearest(soft_), hard = nearest(hard_);
    if (!soft || !hard || std::abs(soft->depth-hard->depth) > tolerance(depth)) return missing;
    const double contrast = hard->signal - soft->signal;
    if (contrast < std::max(15., .5*(soft->spread+hard->spread)+5)) return missing;
    const auto normalized = [&](double value) { return std::clamp((value-soft->signal)/contrast,0.,1.); };
    if (low && high && e.contains("ringLow") && e.contains("ringHigh")) {
        *low = normalized(e.value("ringLow").toDouble());
        *high = normalized(e.value("ringHigh").toDouble());
    }
    return normalized(e.value("signal").toDouble());
}

void EchoCalibration::apply(QVariantMap &point) const
{
    auto e = point.value("echo").toMap();
    double low = missing, high = missing;
    const double center = hardness(e, &low, &high);
    if (!std::isfinite(center)) return;
    e["hardness"] = center;
    point["echo"] = e;
    if (std::isfinite(low) && std::isfinite(high) && e.value("groundQ").toDouble() > 0)
        point["bottom"] = QVariantMap{{"center",center},{"p10",low},{"p90",high},
                                     {"quality",e.value("groundQ")}};
}
} // namespace CarpSpot
