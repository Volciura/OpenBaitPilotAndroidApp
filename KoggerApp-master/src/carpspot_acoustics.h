#pragma once
#include "carpspot_echo.h"
#include <QVariantMap>
#include <limits>

namespace CarpSpot {
// One vote per occupied grid cell. Never mix gain/frequency profiles.
struct EchoCell {
    static constexpr double unknown = std::numeric_limits<double>::quiet_NaN();
    int mode = 0, frequency = 0, profiles = 0, valid = 0;
    double depth = unknown, quality = 0;
    bool mixed = false;
    double frequencyDeltaCm = unknown;
    double first = unknown, second = unknown, lagCm = unknown;
    double tail = unknown, widthCm = unknown, grass = unknown, heightCm = unknown;
};

struct EchoReading {
    int mode, frequency;
    EchoFeatures features;
};

EchoCell summarizeEcho(const QVector<EchoReading> &track, const QVector<int> &indices, double depth);
void attachEcho(QVariantMap &point, const QVector<const EchoCell *> &core,
                const QVector<const EchoCell *> &ring);
QVariantMap mapCell(const EchoCell &cell, double lat, double lon);

// Reference labels are valid only within the survey in which they were recorded.
class EchoCalibration {
public:
    bool add(const QVariantMap &echo, const QString &label);
    double hardness(const QVariantMap &echo, double *low = nullptr, double *high = nullptr) const;
    void apply(QVariantMap &point) const;
    int softCount() const { return soft_.size(); }
    int hardCount() const { return hard_.size(); }
private:
    struct Reference { int mode; bool paired; double depth, signal, spread; };
    QVector<Reference> soft_, hard_;
};
} // namespace CarpSpot
