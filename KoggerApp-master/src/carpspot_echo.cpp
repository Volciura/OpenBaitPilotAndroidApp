#include "carpspot_echo.h"

#include <algorithm>
#include <cmath>

namespace CarpSpot {
namespace {
using Codes = QVector<quint8>;

struct Background {
    double level, mad;
};

Background background(Codes values)
{
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    const int level = *middle;
    for (auto &v : values) v = quint8(std::abs(int(v) - level));
    std::nth_element(values.begin(), middle, values.end());
    return {double(level), double(*middle)};
}

// The second bounce may include an extra trip from the transducer to the
// surface. Search both sides of 2P, without assuming a fixed draft correction.
// Use separate flanking noise measurements as TVG can change with range.
void secondary(const EchoInput &in, EchoFeatures &out)
{
    const auto &a = in.codes;
    const auto index = [&](double delta) {
        return int(std::round((2 * out.peakM + delta - in.offsetM) / in.stepM));
    };
    const int begin = index(-.18), end = index(.28);
    const int left = index(-.35), right = index(.48);
    if (left < 0 || right >= a.size() || index(-.21) - left < 4 ||
        right - index(.31) < 4) return;
    const auto before = background(a.sliced(left, index(-.21) - left));
    const auto after = background(a.sliced(index(.31), right - index(.31) + 1));
    const double level = std::max(before.level, after.level);
    const double mad = std::max(before.mad, after.mad);
    if (std::abs(before.level - after.level) > 40 || mad > 20 || level > 140) return;

    const int q = int(std::max_element(a.cbegin() + begin, a.cbegin() + end + 1) - a.cbegin());
    const double contrast = a[q] - level;
    const double threshold = std::max(24., 5. * mad);
    if (contrast < threshold) {
        // With excessive background a genuine E2 might be entirely masked.
        if (threshold <= 40 && level <= 75) out.secondContrast = 0;
        return;
    }
    if (q == begin || q == end || a[q] >= 253) return;
    if (a[q] >= 250 && a[q + 1] == a[q] && a[q + 2] == a[q]) return;
    // A one-sample glitch does not establish a secondary return.
    if (std::max(a[q - 1], a[q + 1]) < level + .25 * contrast) return;
    out.secondM = in.offsetM + q * in.stepM;
    out.secondContrast = contrast;
}
} // namespace

EchoFeatures analyzeEcho(const EchoInput &in, double depthM)
{
    EchoFeatures out;
    const auto &a = in.codes;
    const double step = in.stepM;
    // Performance and range guards apply before any conversion to an index.
    if (in.damaged || !(step >= .0005 && step <= .03) || a.size() < 24 ||
        a.size() > 1000000 || !(depthM >= .55 && depthM <= 100) ||
        !(in.offsetM >= 0 && in.offsetM < depthM)) return out;

    const auto index = [&](double r) { return int(std::round((r - in.offsetM) / step)); };
    // Chart resolution arrives as a float in metres. Avoid one-bin jumps
    // caused only by converting a hardware 10 mm step through a float.
    const auto bins = [&](double m) { return int(std::ceil(m / step - 1e-5)); };
    const int water = std::max(0, index(std::max(.22, .25 * depthM)));
    const int first = index(depthM - .08), last = index(depthM + .14);
    if (first - water < 8 || last + bins(.15) >= a.size()) return out;

    // Use the earlier half of the water column, keeping a potential canopy
    // out of the noise estimate. Ring-down near the transducer is excluded.
    const auto noise = background(a.sliced(water, std::max(8, (first - water) / 2)));
    if (noise.mad > 24 || noise.level > 145) return out;
    const int p = int(std::max_element(a.cbegin() + first, a.cbegin() + last + 1) - a.cbegin());
    const double contrast = a[p] - noise.level;
    if (p == first || p == last || a[p] >= 253 || contrast < std::max(32., 5. * noise.mad))
        return out;
    if (std::max(a[p - 1], a[p + 1]) < noise.level + .20 * contrast) return out;
    // Some profiles plateau slightly below the largest representable code.
    if (a[p] >= 250 && a[p + 1] == a[p] && a[p + 2] == a[p]) return out;

    out.peakM = in.offsetM + p * step;
    out.peakContrast = contrast;
    // The tracker can lock onto a multiple. Check for a comparable earlier
    // return within the range of plausible surface/casing delays.
    const int halfLo = std::max(0, index(std::max(.20, .5 * out.peakM - .14)));
    const int halfHi = index(.5 * out.peakM + .08);
    if (halfLo <= halfHi &&
        *std::max_element(a.cbegin() + halfLo, a.cbegin() + halfHi + 1)
            >= noise.level + .85 * contrast) return out;

    // A second plausible floor below a putative weed top or an unusually
    // prolonged main return makes substrate and canopy height unsafe to score.
    const int deeper = p + bins(.20);
    const int limit = std::min(int(a.size()), index(2 * out.peakM - .18));
    if (deeper < limit &&
        *std::max_element(a.cbegin() + deeper, a.cbegin() + limit)
            >= noise.level + .72 * contrast) return out;

    const double half = noise.level + .5 * contrast;
    int lo = p, hi = p;
    while (lo > water && a[lo - 1] >= half) --lo;
    while (hi + 1 < a.size() && a[hi + 1] >= half) ++hi;
    if (lo == water || hi + 1 == a.size() || (hi - lo + 1) * step > .25) return out;
    out.widthM = (hi - lo + 1) * step;

    // Fixed physical windows within a mode preserve changes of pulse shape.
    // The transition point is provisional pending a hard reference on the boat.
    const int split = p + bins(in.frequencyKhz > 0 && in.frequencyKhz < 400 ? .08 : .06);
    const int tailEnd = p + bins(.24);
    if (tailEnd >= a.size()) return out;
    double front = 0, late = 0;
    for (int i = lo; i <= tailEnd; ++i) {
        const double excess = std::max(0., a[i] - noise.level);
        if (i < split) front += excess;
        else late += excess;
    }
    out.tail = late / (front + late);

    // Walk upwards from the floor. Require sustained connected backscatter,
    // a quiet band above it, and enough height to separate it from E1.
    const auto active = [&](int i) {
        return a[i] >= noise.level + std::max({18., 3.5 * noise.mad, .12 * contrast});
    };
    const int gap = int(.02 / step + 1e-5);
    int top = p, hits = 1;
    for (int i = p - 1; i >= water && top - i <= gap + 1; --i) {
        if (active(i)) {
            top = i;
            ++hits;
        }
    }
    const int quiet = std::max(3, bins(.07));
    if (top - water < quiet) return out;
    int clutter = 0;
    for (int i = top - quiet; i < top; ++i)
        if (active(i)) ++clutter;
    if (clutter > quiet / 4) return out;

    const double height = (p - top) * step;
    const double minHeight = std::max({.10, .05 * out.peakM, 4 * step});
    if (height >= minHeight - 1e-7 && hits >= .60 * (p - top + 1)) {
        out.plantHeightM = height;
    } else if (height <= std::max(.05, 2 * step) + 1e-7) {
        out.plantHeightM = 0;
    } else {
        return out;
    }

    out.quality = std::clamp(contrast / std::max(100., 10. * noise.mad), 0., 1.);
    out.ambiguous = false;
    secondary(in, out);
    return out;
}
} // namespace CarpSpot
