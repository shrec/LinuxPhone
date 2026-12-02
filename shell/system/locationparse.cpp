#include "locationparse.h"
#include <cmath>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>
#include <QTime>
#include <QTimeZone>

bool nmeaChecksumValid(const QString &sentence)
{
    const QString s = sentence.trimmed();
    const int star = s.indexOf(QLatin1Char('*'));
    if (star < 0)
        return true;  // no checksum to check
    const QString hex = s.mid(star + 1);
    bool ok = false;
    const int expected = hex.size() == 2 ? hex.toInt(&ok, 16) : 0;
    if (!ok)
        return false;
    int sum = 0;
    for (int i = s.startsWith(QLatin1Char('$')) ? 1 : 0; i < star; ++i)
        sum ^= s.at(i).toLatin1();
    return sum == expected;
}

double nmeaCoordinate(const QString &value, const QString &hemisphere, bool latitude)
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    bool ok = false;
    const double v = value.toDouble(&ok);
    if (!ok || v < 0.0 || !std::isfinite(v))
        return nan;
    // Degrees take two (latitude) or three (longitude) digits, minutes two before the dot.
    const int dot = value.indexOf(QLatin1Char('.'));
    const int intDigits = dot < 0 ? static_cast<int>(value.size()) : dot;
    if (intDigits != (latitude ? 4 : 5))
        return nan;
    const int degrees = static_cast<int>(v / 100.0);
    const double minutes = v - degrees * 100.0;
    if (minutes >= 60.0)
        return nan;
    const double result = degrees + minutes / 60.0;
    if (result > (latitude ? 90.0 : 180.0))
        return nan;
    if (hemisphere == QLatin1String(latitude ? "N" : "E"))
        return result;
    if (hemisphere == QLatin1String(latitude ? "S" : "W"))
        return -result;
    return nan;
}

QDateTime nmeaDateTime(const QString &time, const QDate &date)
{
    static const QRegularExpression pattern(QStringLiteral("^(\\d{2})(\\d{2})(\\d{2})(\\.\\d+)?$"));
    const QRegularExpressionMatch m = pattern.match(time);
    if (!m.hasMatch() || !date.isValid())
        return QDateTime();
    const int h = m.captured(1).toInt();
    const int min = m.captured(2).toInt();
    const int s = m.captured(3).toInt();
    const int ms = m.captured(4).isEmpty() ? 0 : static_cast<int>(m.captured(4).toDouble() * 1000.0 + 0.5);
    const QTime t(h, min, s, ms > 999 ? 999 : ms);
    if (!t.isValid())
        return QDateTime();
    return QDateTime(date, t, QTimeZone::UTC);
}

static QString field(const QStringList &fields, int index)
{
    return index < fields.size() ? fields.at(index) : QString();
}

NmeaInfo parseNmea(const QString &text, const QDate &today)
{
    LocationFix gga;
    LocationFix rmc;
    bool haveGga = false;
    bool haveGsa = false;
    int ggaSats = -1;
    int gsaSats = 0;
    double ggaHdop = -1.0;
    double gsaHdop = -1.0;
    QMap<QString, int> viewByTalker;

    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\\r\\n]+")), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QString s = line.trimmed();
        if (!s.startsWith(QLatin1Char('$')) || !nmeaChecksumValid(s))
            continue;
        QString body = s.mid(1);
        const int star = body.indexOf(QLatin1Char('*'));
        if (star >= 0)
            body.truncate(star);
        const QStringList f = body.split(QLatin1Char(','));
        const QString id = f.first();
        if (id.size() != 5)
            continue;  // proprietary ("$P...") or damaged
        const QString talker = id.left(2);
        const QString type = id.mid(2);

        if (type == QLatin1String("GGA") && f.size() >= 10) {  // a cut-off sentence says nothing
            haveGga = true;
            bool ok = false;
            const int quality = field(f, 6).toInt();
            const int sats = field(f, 7).toInt(&ok);
            ggaSats = ok && sats >= 0 ? sats : -1;
            bool hdopOk = false;
            const double hdop = field(f, 8).toDouble(&hdopOk);
            ggaHdop = hdopOk && hdop >= 0.0 ? hdop : -1.0;
            const double lat = nmeaCoordinate(field(f, 2), field(f, 3), true);
            const double lon = nmeaCoordinate(field(f, 4), field(f, 5), false);
            if (quality > 0 && std::isfinite(lat) && std::isfinite(lon)) {
                gga.valid = true;
                gga.latitude = lat;
                gga.longitude = lon;
                bool altOk = false;
                const double alt = field(f, 9).toDouble(&altOk);
                if (altOk)
                    gga.altitude = alt;
                gga.time = nmeaDateTime(field(f, 1), today);
            }
        } else if (type == QLatin1String("RMC") && f.size() >= 10) {
            const double lat = nmeaCoordinate(field(f, 3), field(f, 4), true);
            const double lon = nmeaCoordinate(field(f, 5), field(f, 6), false);
            if (field(f, 2) == QLatin1String("A") && std::isfinite(lat) && std::isfinite(lon)) {
                rmc.valid = true;
                rmc.latitude = lat;
                rmc.longitude = lon;
                QDate date = today;
                const QString d = field(f, 9);  // ddmmyy
                if (d.size() == 6) {
                    const QDate parsed(2000 + d.mid(4, 2).toInt(), d.mid(2, 2).toInt(), d.left(2).toInt());
                    if (parsed.isValid())
                        date = parsed;
                }
                rmc.time = nmeaDateTime(field(f, 1), date);
            }
        } else if (type == QLatin1String("GSA") && f.size() >= 15) {
            haveGsa = true;
            for (int i = 3; i <= 14; ++i) {
                if (!field(f, i).isEmpty())
                    ++gsaSats;
            }
            bool ok = false;
            const double hdop = field(f, 16).toDouble(&ok);
            if (ok && hdop >= 0.0)
                gsaHdop = hdop;
        } else if (type == QLatin1String("GSV") && f.size() >= 4) {
            bool ok = false;
            const int inView = field(f, 3).toInt(&ok);
            if (ok && inView >= 0)
                viewByTalker[talker] = qMax(viewByTalker.value(talker), inView);  // repeated in every message
        }
    }

    NmeaInfo info;
    if (gga.valid) {
        info.fix = gga;
        if (rmc.valid && rmc.time.isValid())
            info.fix.time = rmc.time;  // RMC carries the real date
    } else if (rmc.valid) {
        info.fix = rmc;
    }
    info.hdop = ggaHdop >= 0.0 ? ggaHdop : gsaHdop;
    if (info.fix.valid && info.hdop >= 0.0)
        info.fix.accuracy = info.hdop * kNmeaMetresPerHdop;
    info.satellitesInUse = ggaSats >= 0 ? ggaSats : haveGsa ? gsaSats : haveGga ? 0 : -1;
    if (!viewByTalker.isEmpty()) {
        int total = 0;
        for (auto it = viewByTalker.cbegin(); it != viewByTalker.cend(); ++it)
            total += it.value();
        info.satellitesInView = total;
    }
    return info;
}

QDateTime parseGpsTime(const QString &text, const QDate &today)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return QDateTime();
    QDateTime dt = nmeaDateTime(t, today);  // "hhmmss(.ss)": checked first, ISO parsing might misread digits
    if (dt.isValid())
        return dt;
    dt = QDateTime::fromString(t, Qt::ISODate);
    if (dt.isValid())
        return dt.toUTC();
    static const QStringList formats = {QStringLiteral("yyyyMMdd'T'HHmmss'Z'"), QStringLiteral("yyyyMMdd'T'HHmmss.zzz'Z'"),
                                        QStringLiteral("yyyyMMdd'T'HHmmss")};
    for (const QString &format : formats) {
        dt = QDateTime::fromString(t, format);
        if (dt.isValid())
            return QDateTime(dt.date(), dt.time(), QTimeZone::UTC);
    }
    return nmeaDateTime(t, today);
}

LocationFix parseGpsRaw(const QVariantMap &raw)
{
    LocationFix fix;
    bool latOk = false;
    bool lonOk = false;
    const double lat = raw.value(QStringLiteral("latitude")).toDouble(&latOk);
    const double lon = raw.value(QStringLiteral("longitude")).toDouble(&lonOk);
    if (!latOk || !lonOk || !std::isfinite(lat) || !std::isfinite(lon) || std::fabs(lat) > 90.0 || std::fabs(lon) > 180.0)
        return fix;
    fix.valid = true;
    fix.latitude = lat;
    fix.longitude = lon;
    bool altOk = false;
    const double alt = raw.value(QStringLiteral("altitude")).toDouble(&altOk);
    if (altOk && std::isfinite(alt))
        fix.altitude = alt;
    fix.time = parseGpsTime(raw.value(QStringLiteral("utc-time")).toString());
    return fix;
}

LocationReading mergeLocation(const LocationFix &raw, const NmeaInfo &nmea)
{
    LocationReading r;
    r.fix = raw.valid ? raw : nmea.fix;
    if (r.fix.valid) {
        if (r.fix.accuracy < 0.0 && nmea.hdop >= 0.0)
            r.fix.accuracy = nmea.hdop * kNmeaMetresPerHdop;
        if (std::isnan(r.fix.altitude) && nmea.fix.valid)
            r.fix.altitude = nmea.fix.altitude;
    }
    r.satellitesInUse = nmea.satellitesInUse;
    r.satellitesInView = nmea.satellitesInView;
    return r;
}
