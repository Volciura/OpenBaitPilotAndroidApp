#pragma once

#include "carpspot_echo.h"
#include <QVariantMap>
#include <QVector>
#include <limits>

class Dataset;

namespace CarpSpot {
// Samples in acquisition order. No references back into a live Dataset.
struct Sample {
    double lat = 0;
    double lon = 0;
    double depthM = 0;
    double temperatureC = std::numeric_limits<double>::quiet_NaN();
    qint64 utcMs = 0; // 0 if no UTC clock, including MAVLink time since boot
    EchoInput echo; // immutable primary profile, optional for older datasets
};

// On the Dataset owner thread, outside file import and position reconstruction.
QVector<Sample> collect(Dataset *dataset, QString *error = nullptr);

// Pure QtCore calculation. Targets are {id, lat, lon, [placeId, slot, name]}.
// The caller supplies day/solar_deg and confirms access separately before ranking.
QVariantMap survey(const QVector<Sample> &samples, const QVariantList &targets,
                   double radiusM, double noiseM, qint64 atMs, QString *error = nullptr);
}
