#pragma once
#include <QVariantMap>
#include <QUrl>

namespace CarpSpot {
double solarAltitude(double lat, double lon, qint64 atMs);
QUrl weatherUrl(double lat, double lon);
QByteArray download(const QUrl &url);
QVariantMap forecast(const QByteArray &json, qint64 receivedMs, qint64 nowMs, qint64 targetMs);
}
