#include "carpspot_survey.h"
#include "dataset.h"

#include <QThread>
#include <cmath>

namespace CarpSpot {
namespace {
EchoInput measuredEcho(const Epoch::Echogram &chart)
{
    const auto &p = chart.chartParameters_;
    const auto &r = chart.recordParameters_;
    EchoInput echo;
    // v1 is interleaved, not evidence of two downward-looking frequencies.
    // XTF imports also use v0, but have no Kogger board or acquisition setup.
    if (p.version != Parsers::v0 || (p.boardVersion == BoardNone && r.isNull()) ||
        p.boardVersion == BoardSideEnhanced || p.boardVersion == BoardNanoSSS ||
        p.boardVersion == BoardPULSEblue_DSS)
        return echo;

    echo.stepM = chart.resolution;
    echo.offsetM = chart.offset;
    echo.frequencyKhz = r.freq; // DevDriver::transFreq is already in kHz.
    // The processed bottom tracker currently measures from sample zero,
    // so it does not share the absolute range axis of a shifted profile.
    using Source = Epoch::DistProcessing::DistanceSource;
    if (r.monoEcho.isEmpty() || !p.errList.isEmpty() ||
        !(echo.stepM > 0 && echo.stepM <= 1 && echo.offsetM >= 0 && echo.offsetM <= 100) ||
        (chart.bottomProcessing.source == Source::DistanceSourceProcessing && echo.offsetM != 0) ||
        (r.count && r.count != r.monoEcho.size()) ||
        (r.resol && (std::abs(1000 * echo.stepM - r.resol) > .01 ||
                     std::abs(1000 * echo.offsetM - double(r.offset) * r.resol) > .01))) {
        echo.damaged = true;
        return echo;
    }
    echo.codes = r.monoEcho;
    // Include both actual geometry and advertised setup. Unknown metadata
    // remain zero so an old recording cannot mix with a known setup.
    echo.mode = QString::asprintf("b%d/v%d/f%d/p%d/g%d/c%u/n%d/r%d/o%d/s%d-%d-%d",
        int(p.boardVersion), int(p.version), int(r.freq), int(r.pulse), int(r.boost),
        unsigned(r.soundSpeed), int(echo.codes.size()), qRound(1000 * echo.stepM),
        qRound(1000 * echo.offsetM), int(r.count), int(r.resol), int(r.offset));
    return echo;
}
} // namespace

QVector<Sample> collect(Dataset *dataset, QString *error)
{
    if (error) error->clear();
    const auto fail = [error](const QString &message) {
        if (error) *error = message;
        return QVector<Sample>{};
    };
    if (!dataset || dataset->thread() != QThread::currentThread())
        return fail(QStringLiteral("Нет доступа к промеру в главном потоке."));
    if (dataset->isSpatialPreparing())
        return fail(QStringLiteral("Дождитесь окончания привязки эхограммы к карте."));
    if (dataset->getBottomTrackParam().preset == BottomTrackPreset::BottomTrackSideScan)
        return fail(QStringLiteral("Для анализа глубин нужен вертикальный луч."));
    const auto channels = dataset->channelsList();
    const int count = dataset->sizeThreadSafe();
    if (channels.isEmpty() || count == 0 || !dataset->hasPositionData())
        return fail(QStringLiteral("Нужен промер эхолотом с координатами GPS."));

    // Match Dataset's primary bottom track. Never interleave ranges from different beams.
    const auto &channel = channels.first();
    using Source = Epoch::DistProcessing::DistanceSource;
    QVector<Sample> result;
    // Keep the GUI snapshot bounded even for long recordings. Do not stride over
    // epochs: GPS may appear on just one ping in a group.
    constexpr int maxEpochs = 60000;
    const int first = std::max(0, count - maxEpochs);
    result.reserve(count - first);
    QString previousMode;
    for (int i = first; i < count; ++i) {
        // Short read lock in fromIndexCopy. Echograms remain implicitly shared.
        auto epoch = dataset->fromIndexCopy(i);
        if (!epoch.isPosAvail() || epoch.getPositionDataType() != DataType::kRaw)
            continue;
        const auto pos = epoch.getPositionGNSS();
        const double lat = pos.lla.latitude, lon = pos.lla.longitude;
        if (!(std::abs(lat) <= 85 && std::abs(lon) <= 180) || (lat == 0 && lon == 0))
            continue;
        // Dataset::addAttImpl creates this synthetic raw fix during sensor zeroing.
        if (lat == double(55.0151f) && lon == double(21.1183f) && pos.time.nanoSec == 100)
            continue;
        const auto chart = epoch.chartCopy(channel.channelId_, channel.subChannelId_);
        const auto &bottom = chart.bottomProcessing;
        if (!chart.isValid() || (bottom.source != Source::DistanceSourceProcessing &&
                                  bottom.source != Source::DistanceSourceLoad) ||
            !(bottom.distance >= 0.01 && bottom.distance <= 100))
            continue;
        Sample sample{lat, lon, bottom.distance};
        if (channel.subChannelId_ == 0 && epoch.getChartsSizeByChannelId(channel.channelId_) == 1)
            sample.echo = measuredEcho(chart);
        // Completion of a burst can be delayed until the next burst starts.
        // On a configuration transition do not bind the boundary ping to the new settings.
        if (!sample.echo.mode.isEmpty()) {
            if (!previousMode.isEmpty() && previousMode != sample.echo.mode)
                sample.echo.damaged = true;
            previousMode = sample.echo.mode;
        }
        if (epoch.temperatureAvail() && epoch.temperature() >= 0 && epoch.temperature() <= 45)
            sample.temperatureC = epoch.temperature();
        if (pos.time.sec >= 946684800 && qint64(pos.time.sec) < 4102444800LL &&
            pos.time.nanoSec >= 0 && pos.time.nanoSec < 1000000000)
            sample.utcMs = qint64(pos.time.sec) * 1000 + pos.time.nanoSec / 1000000;
        result.append(sample);
    }
    const auto current = dataset->channelsList();
    if (current.isEmpty() || dataset->sizeThreadSafe() < count || dataset->isSpatialPreparing() ||
        current.first().channelId_ != channel.channelId_ ||
        current.first().subChannelId_ != channel.subChannelId_)
        return fail(QStringLiteral("Промер изменился. Повторите расчёт."));
    if (result.isEmpty())
        return fail(QStringLiteral("Нет замеров с GPS и распознанным дном в одной эпохе. Проверьте GPS и обработку дна."));
    return result;
}
}
