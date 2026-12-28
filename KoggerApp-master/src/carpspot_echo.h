#pragma once

#include <QString>
#include <QVector>
#include <limits>

namespace CarpSpot {
// One complete down-looking echogram, before display gain or gap repair.
// Depth, offset and peak ranges must all refer to the transducer.
struct EchoInput {
    QVector<quint8> codes;
    double stepM = 0, offsetM = 0;
    int frequencyKhz = 0;
    QString mode;
    bool damaged = false;
};

struct EchoFeatures {
    static constexpr double unknown = std::numeric_limits<double>::quiet_NaN();
    double peakM = unknown;
    double peakContrast = unknown;   // background-subtracted byte codes, not dB
    double secondM = unknown;
    double secondContrast = unknown; // 0 = covered but below threshold, NaN = unusable
    double tail = unknown;           // fraction of positive code sum in late E1
    double widthM = unknown;         // width at half of peak contrast
    double plantHeightM = unknown;   // 0 = clear, positive = candidate attached growth
    double quality = 0;              // signal quality heuristic, not a probability
    bool ambiguous = true;
};

// Pure per-ping computation. The caller checks recurrence, slope and comparable
// operating modes before assigning a substrate or vegetation score.
EchoFeatures analyzeEcho(const EchoInput &input, double depthM);
} // namespace CarpSpot
