#pragma once
#include <limits>
#include <QDate>
#include <QDateTime>
#include <QString>
#include <QVariantMap>

// Pure parsing of what a GNSS receiver reports through ModemManager's Location interface: the NMEA sentences
// (gps-nmea) and the raw fix dictionary (gps-raw). Qt6::Core only, no D-Bus: unit-tested by tst_location. The
// backend (modemlocationbackend.*) only moves the data; the service (locationservice.h) only keeps it.

// One position. `valid` is false when there is no fix; then the other fields mean nothing.
struct LocationFix {
    bool valid = false;
    double latitude = 0.0;   // degrees, -90..90 (south negative)
    double longitude = 0.0;  // degrees, -180..180 (west negative)
    double altitude = std::numeric_limits<double>::quiet_NaN();  // metres above sea level, NaN when unknown
    double accuracy = -1.0;  // estimated horizontal error in metres, -1 when unknown
    QDateTime time;          // UTC time of the fix, invalid when the receiver did not say
};

// What a batch of NMEA sentences says.
struct NmeaInfo {
    LocationFix fix;           // from GGA (quality > 0) or RMC (status A); invalid without a fix
    double hdop = -1.0;        // horizontal dilution of precision from GGA / GSA, -1 when unknown
    int satellitesInUse = -1;  // GGA's count, else the satellites named by GSA; -1 when no sentence says
    int satellitesInView = -1; // GSV's total summed over the constellations; -1 when no GSV came
};

// The merged answer of both sources.
struct LocationReading {
    LocationFix fix;
    int satellitesInUse = -1;
    int satellitesInView = -1;
};

// Metres of horizontal error per unit of HDOP: the nominal user range error of a consumer GNSS receiver. An
// estimate, used only when the receiver gives no error figure of its own.
constexpr double kNmeaMetresPerHdop = 5.0;

// True when the sentence has no "*HH" checksum, or the checksum (XOR of the characters between '$' and '*')
// matches.
bool nmeaChecksumValid(const QString &sentence);

// NMEA "ddmm.mmmm" / "dddmm.mmmm" plus "N"/"S"/"E"/"W" to signed degrees; NaN when malformed or out of range.
double nmeaCoordinate(const QString &value, const QString &hemisphere, bool latitude);

// NMEA time "hhmmss(.sss)" on `date`, as a UTC time (invalid when malformed).
QDateTime nmeaDateTime(const QString &time, const QDate &date);

// Reads sentences separated by CR/LF. Sentences that are not NMEA, or whose checksum is wrong, are ignored.
// Empty input gives an all-unknown result. `today` stands in for the date when the batch has no RMC.
NmeaInfo parseNmea(const QString &text, const QDate &today = QDateTime::currentDateTimeUtc().date());

// The gps-raw dictionary (keys "latitude", "longitude", "altitude", "utc-time"). Without a latitude and a
// longitude there is no fix.
LocationFix parseGpsRaw(const QVariantMap &raw);

// ModemManager's utc-time: ISO 8601 (also the basic "20211012T101425Z" form) or NMEA "hhmmss(.ss)".
QDateTime parseGpsTime(const QString &text, const QDate &today = QDateTime::currentDateTimeUtc().date());

// Both sources together: the raw fix wins when it has one, else the NMEA one; the accuracy falls back to
// hdop * kNmeaMetresPerHdop; the satellite counts come from NMEA.
LocationReading mergeLocation(const LocationFix &raw, const NmeaInfo &nmea);
