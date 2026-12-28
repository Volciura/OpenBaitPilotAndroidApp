#pragma once

#include <QVariantMap>

namespace CarpSpot {
// Pure computation on a survey and a snapshot of FishingJournal::entries().
// Empty result means invalid input. A successful survey can have an empty order.
QVariantMap rank(const QVariantMap &survey, const QVariantList &entries, int lake,
                 qint64 atMs, QString *error = nullptr);
}
