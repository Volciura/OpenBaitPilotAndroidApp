#include "carpspot_weather.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <QUrlQuery>
#include <QtMath>
#include <cmath>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#else
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#endif

namespace CarpSpot {

double solarAltitude(double lat, double lon, qint64 atMs) {
    // NOAA fractional year approximation, using UTC throughout (east positive).
    const auto t=QDateTime::fromMSecsSinceEpoch(atMs,QTimeZone::UTC);
    const double minute=t.time().msecsSinceStartOfDay()/60000.;
    const double g=qDegreesToRadians(360.)/t.date().daysInYear() *
                   (t.date().dayOfYear()-1+minute/1440.-.5);
    const double equation=229.18*(.000075+.001868*cos(g)-.032077*sin(g)
                                   -.014615*cos(2*g)-.040849*sin(2*g));
    const double decl=.006918-.399912*cos(g)+.070257*sin(g)-.006758*cos(2*g)
                    +.000907*sin(2*g)-.002697*cos(3*g)+.00148*sin(3*g);
    const double h=qDegreesToRadians((minute+equation)/4+lon-180);
    const double phi=qDegreesToRadians(lat);
    return qRadiansToDegrees(asin(qBound(-1., sin(phi)*sin(decl)+cos(phi)*cos(decl)*cos(h),1.)));
}

QUrl weatherUrl(double lat, double lon) {
    QUrl url("https://api.open-meteo.com/v1/forecast");
    QUrlQuery q;
    q.addQueryItem("latitude",QString::number(lat,'f',2));
    q.addQueryItem("longitude",QString::number(lon,'f',2));
    q.addQueryItem("hourly","temperature_2m,wind_speed_10m,wind_direction_10m,cloud_cover,pressure_msl,precipitation");
    q.addQueryItem("wind_speed_unit","ms");
    q.addQueryItem("timeformat","unixtime");
    q.addQueryItem("timezone","GMT");
    q.addQueryItem("past_hours","3");
    q.addQueryItem("forecast_hours","26");
    url.setQuery(q);
    return url;
}

// Always run in the background. No unencrypted fallback or bearer changes.
QByteArray download(const QUrl &url) {
#ifdef Q_OS_ANDROID
    auto endpoint=QJniObject::fromString(url.toString(QUrl::FullyEncoded));
    const auto reply=QJniObject::callStaticObjectMethod("org/kogger/koggerapp/CarpWeather",
        "fetch","(Ljava/lang/String;)Ljava/lang/String;",endpoint.object<jstring>());
    return reply.isValid()?reply.toString().toUtf8():QByteArray{};
#else
    QNetworkAccessManager network;
    QNetworkRequest req(url);
    req.setTransferTimeout(12000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    QEventLoop wait;
    auto reply=network.get(req);
    QObject::connect(reply,&QNetworkReply::finished,&wait,&QEventLoop::quit);
    if (!reply->isFinished()) wait.exec();
    if (reply->error()!=QNetworkReply::NoError || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)!=200 ||
        reply->bytesAvailable()>131072) return {};
    return reply->readAll();
#endif
}

// Model age is time since retrieval. Horizon quality is attenuated separately.
QVariantMap forecast(const QByteArray &json, qint64 receivedMs,qint64 nowMs,qint64 targetMs) {
    constexpr qint64 hour=3600000;
    if (json.isEmpty() || json.size()>131072 || receivedMs<=0 || nowMs<receivedMs ||
        nowMs-receivedMs>=6*hour || targetMs<nowMs || targetMs-nowMs>24*hour) return {};
    const auto obj=QJsonDocument::fromJson(json).object();
    const auto data=obj["hourly"].toObject(), units=obj["hourly_units"].toObject();
    const auto times=data["time"].toArray();
    const qint64 slot=targetMs/hour*3600;
    int index=-1;
    for (int i=0;i<times.size();++i)
        if (times.at(i).toInteger(-1)==slot) { index=i; break; }
    if (index<0 || units["time"]!="unixtime") return {};
    auto number=[&](const char *name,int i,double lo,double hi) {
        const double x=data[name].toArray().at(i).toDouble(qQNaN());
        return x>=lo && x<=hi ? x : qQNaN();
    };
    QVariantMap w;
    const double air=number("temperature_2m",index,-60,60);
    const double clouds=number("cloud_cover",index,0,100);
    if (std::isfinite(clouds) && units["cloud_cover"]=="%") w["cloud"]=clouds/100;
    if (std::isfinite(air) && units["temperature_2m"]=="°C") w["airC"]=air;
    const double pressure=number("pressure_msl",index,700,1100);
    const double rain=number("precipitation",index,0,1000);
    if (std::isfinite(pressure) && units["pressure_msl"]=="hPa") w["pressureHpa"]=pressure;
    if (std::isfinite(rain) && units["precipitation"]=="mm") w["rainMm"]=rain;
    if (index>=2 && w.contains("airC") && units["wind_speed_10m"]=="m/s" &&
        units["wind_direction_10m"]=="°") {
        double east=0,north=0,total=0;
        bool ok=true;
        for (int j=0;j<3;++j) {
            const double speed=number("wind_speed_10m",index-j,0,100);
            const double dir=number("wind_direction_10m",index-j,0,360);
            if (times.at(index-j).toInteger(-1)!=slot-j*3600 || !std::isfinite(speed) ||
                (!std::isfinite(dir) && speed>0)) { ok=false; break; }
            if (!speed) continue;
            total+=speed;
            east+=speed*sin(qDegreesToRadians(dir));
            north+=speed*cos(qDegreesToRadians(dir));
        }
        if (ok) {
            double from=qRadiansToDegrees(atan2(east,north));
            if (from<0) from+=360;
            w["wind"]=QVariantMap{{"speed_ms",total/3},{"air_c",air},{"from_deg",from},
                {"persistence",total>0?qMin(1.,std::hypot(east,north)/total):0.}};
        }
    }
    if (!w.contains("cloud") && !w.contains("wind")) return {};
    w["age_h"]=(nowMs-receivedMs)/double(hour);
    w["quality"]=.85*(1.-.4*(targetMs-nowMs)/(24.*hour));
    return w;
}
}
