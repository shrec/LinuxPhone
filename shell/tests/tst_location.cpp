#include <cmath>
#include <memory>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>
#include "fakelocationbackend.h"
#include "locationparse.h"
#include "locationservice.h"

// Two parts: the pure NMEA / gps-raw parsing (locationparse.h), and LocationService against
// FakeLocationBackend (no ModemManager, no D-Bus connection; the fake applies every request at once, so no
// event loop is needed). QSettings is pointed at a temp directory: the service remembers its switch there.

static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

static const QDate kToday(2026, 12, 12);

// Real sentences from the NMEA 0183 examples; the checksums were computed with the XOR rule.
static const char kGga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
static const char kRmc[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,121226,003.1,W*61";
static const char kGsv[] = "$GPGSV,2,1,08,01,40,083,46,02,17,308,41,12,07,344,39,14,22,228,45*75";
// What the Mi A2 printed indoors: no fix, nothing in use.
static const char kGsaNoFix[] = "$GPGSA,A,1,,,,,,,,,,,,,,,";
static const char kGgaNoFix[] = "$GPGGA,,,,,,0,,,,,,,,";

static QString lines(std::initializer_list<const char *> sentences)
{
    QString text;
    for (const char *s : sentences)
        text += QString::fromLatin1(s) + QStringLiteral("\r\n");
    return text;
}

static LocationReading openSky()
{
    LocationReading r;
    r.fix.valid = true;
    r.fix.latitude = 41.7151;
    r.fix.longitude = 44.8271;
    r.fix.altitude = 450.0;
    r.fix.accuracy = 8.0;
    r.fix.time = QDateTime(QDate(2026, 12, 12), QTime(10, 0, 0), QTimeZone::UTC);
    r.satellitesInUse = 9;
    r.satellitesInView = 14;
    return r;
}

// The service owns the backend; `fake` stays valid as long as the rig lives.
struct Rig {
    FakeLocationBackend *fake = new FakeLocationBackend;
    LocationService service{std::unique_ptr<LocationBackend>(fake)};
};

class TstLocation : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_settingsDir;

private slots:
    void initTestCase()
    {
        QVERIFY(m_settingsDir.isValid());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void init()
    {
        QSettings settings(QStringLiteral("revive"), QStringLiteral("shell"));
        settings.remove(QStringLiteral("locationEnabled"));
        settings.sync();
    }

    // ---- parsing ----

    void checksumIsChecked()
    {
        QVERIFY(nmeaChecksumValid(QString::fromLatin1(kGga)));
        QVERIFY(nmeaChecksumValid(QString::fromLatin1(kRmc)));
        QVERIFY(nmeaChecksumValid(QString::fromLatin1(kGsv)));
        QVERIFY(nmeaChecksumValid(QString::fromLatin1(kGsaNoFix)));  // no checksum: nothing to check
        QString broken = QString::fromLatin1(kGga);
        broken.replace(QStringLiteral("4807"), QStringLiteral("4808"));
        QVERIFY(!nmeaChecksumValid(broken));
        QVERIFY(!nmeaChecksumValid(QStringLiteral("$GPGGA,1*ZZ")));
        QVERIFY(!nmeaChecksumValid(QStringLiteral("$GPGGA,1*4")));
    }

    void coordinatesConvertToDegrees()
    {
        QVERIFY(near(nmeaCoordinate(QStringLiteral("4807.038"), QStringLiteral("N"), true), 48.1173));
        QVERIFY(near(nmeaCoordinate(QStringLiteral("4807.038"), QStringLiteral("S"), true), -48.1173));
        QVERIFY(near(nmeaCoordinate(QStringLiteral("01131.000"), QStringLiteral("E"), false), 11.516666667));
        QVERIFY(near(nmeaCoordinate(QStringLiteral("01131.000"), QStringLiteral("W"), false), -11.516666667));
        QVERIFY(near(nmeaCoordinate(QStringLiteral("0000.000"), QStringLiteral("N"), true), 0.0));
    }

    void malformedCoordinatesAreNaN()
    {
        QVERIFY(std::isnan(nmeaCoordinate(QString(), QStringLiteral("N"), true)));
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("abc"), QStringLiteral("N"), true)));
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("4807.038"), QStringLiteral("E"), true)));   // wrong hemisphere
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("4807.038"), QString(), true)));
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("4861.000"), QStringLiteral("N"), true)));   // 61 minutes
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("9100.000"), QStringLiteral("N"), true)));   // beyond the pole
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("01131.000"), QStringLiteral("E"), true)));  // longitude digits
        QVERIFY(std::isnan(nmeaCoordinate(QStringLiteral("18100.000"), QStringLiteral("E"), false)));
    }

    void ggaGivesAFix()
    {
        const NmeaInfo info = parseNmea(lines({kGga}), kToday);
        QVERIFY(info.fix.valid);
        QVERIFY(near(info.fix.latitude, 48.1173));
        QVERIFY(near(info.fix.longitude, 11.516666667));
        QVERIFY(near(info.fix.altitude, 545.4));
        QCOMPARE(info.satellitesInUse, 8);
        QVERIFY(near(info.hdop, 0.9));
        QVERIFY(near(info.fix.accuracy, 0.9 * kNmeaMetresPerHdop));
        QCOMPARE(info.satellitesInView, -1);  // no GSV in the batch
        QCOMPARE(info.fix.time, QDateTime(kToday, QTime(12, 35, 19), QTimeZone::UTC));  // no RMC: today's date
    }

    void rmcCarriesTheDate()
    {
        const NmeaInfo info = parseNmea(lines({kGga, kRmc}), kToday);
        QVERIFY(info.fix.valid);
        QCOMPARE(info.fix.time, QDateTime(QDate(2026, 12, 12), QTime(12, 35, 19), QTimeZone::UTC));
        const NmeaInfo rmcOnly = parseNmea(lines({kRmc}), QDate(2020, 1, 1));
        QVERIFY(rmcOnly.fix.valid);
        QVERIFY(near(rmcOnly.fix.latitude, 48.1173));
        QVERIFY(std::isnan(rmcOnly.fix.altitude));
        QCOMPARE(rmcOnly.fix.time.date(), QDate(2026, 12, 12));
    }

    void voidRmcIsNoFix()
    {
        const QString text = QStringLiteral("$GPRMC,123519,V,4807.038,N,01131.000,E,,,121226,,\r\n");
        QVERIFY(!parseNmea(text, kToday).fix.valid);
    }

    void noFixSentencesFromTheDevice()
    {
        const NmeaInfo info = parseNmea(lines({kGsaNoFix, kGgaNoFix}), kToday);
        QVERIFY(!info.fix.valid);
        QCOMPARE(info.satellitesInUse, 0);
        QCOMPARE(info.satellitesInView, -1);
        QVERIFY(info.hdop < 0.0);
        // GGA with quality 0 even when it carries coordinates is no fix
        const QString zeroQuality = QStringLiteral("$GPGGA,123519,4807.038,N,01131.000,E,0,00,,,M,,M,,\r\n");
        QVERIFY(!parseNmea(zeroQuality, kToday).fix.valid);
    }

    void gsaCountsTheSatellitesInUse()
    {
        const QString text = QStringLiteral("$GNGSA,A,3,01,02,03,,,,,,,,,,1.5,1.1,1.0\r\n"
                                            "$GNGSA,A,3,65,66,,,,,,,,,,,1.5,1.1,1.0\r\n");
        const NmeaInfo info = parseNmea(text, kToday);
        QCOMPARE(info.satellitesInUse, 5);
        QVERIFY(near(info.hdop, 1.1));
        QVERIFY(!info.fix.valid);  // GSA alone is no position
    }

    void gsvGivesTheSatellitesInViewPerConstellation()
    {
        const QString text = lines({kGsv})
                             + QStringLiteral("$GPGSV,2,2,08,15,26,011,40,19,09,119,35,20,40,254,42,24,58,172,44\r\n")
                             + QStringLiteral("$GLGSV,1,1,05,65,40,083,46,66,17,308,41\r\n");
        const NmeaInfo info = parseNmea(text, kToday);
        QCOMPARE(info.satellitesInView, 8 + 5);  // GP once (it repeats in every message), GL once
        QCOMPARE(info.satellitesInUse, -1);
    }

    void badSentencesAreIgnored()
    {
        QString broken = QString::fromLatin1(kGga);
        broken.replace(QStringLiteral("4807"), QStringLiteral("4808"));  // checksum no longer matches
        const QString text = broken + QStringLiteral("\r\nnot nmea at all\r\n$PQXFI,1,2,3\r\n$GPGGA\r\n");
        const NmeaInfo info = parseNmea(text, kToday);
        QVERIFY(!info.fix.valid);
        QCOMPARE(info.satellitesInUse, -1);
        const NmeaInfo empty = parseNmea(QString(), kToday);
        QVERIFY(!empty.fix.valid);
        QCOMPARE(empty.satellitesInUse, -1);
        QCOMPARE(empty.satellitesInView, -1);
        QVERIFY(empty.hdop < 0.0);
    }

    void gpsRawFix()
    {
        QVariantMap raw;
        raw.insert(QStringLiteral("latitude"), 41.7151);
        raw.insert(QStringLiteral("longitude"), 44.8271);
        raw.insert(QStringLiteral("altitude"), 450.5);
        raw.insert(QStringLiteral("utc-time"), QStringLiteral("20261212T100000Z"));
        const LocationFix fix = parseGpsRaw(raw);
        QVERIFY(fix.valid);
        QVERIFY(near(fix.latitude, 41.7151));
        QVERIFY(near(fix.longitude, 44.8271));
        QVERIFY(near(fix.altitude, 450.5));
        QVERIFY(fix.accuracy < 0.0);
        QCOMPARE(fix.time, QDateTime(QDate(2026, 12, 12), QTime(10, 0, 0), QTimeZone::UTC));
    }

    void gpsRawWithoutAPositionIsNoFix()
    {
        QVERIFY(!parseGpsRaw(QVariantMap()).valid);
        QVariantMap onlyLatitude;
        onlyLatitude.insert(QStringLiteral("latitude"), 41.7);
        QVERIFY(!parseGpsRaw(onlyLatitude).valid);
        QVariantMap outOfRange;
        outOfRange.insert(QStringLiteral("latitude"), 123.0);
        outOfRange.insert(QStringLiteral("longitude"), 44.0);
        QVERIFY(!parseGpsRaw(outOfRange).valid);
        QVariantMap noAltitude;
        noAltitude.insert(QStringLiteral("latitude"), 41.7);
        noAltitude.insert(QStringLiteral("longitude"), 44.8);
        const LocationFix fix = parseGpsRaw(noAltitude);
        QVERIFY(fix.valid);
        QVERIFY(std::isnan(fix.altitude));
        QVERIFY(!fix.time.isValid());
    }

    void gpsTimeFormats()
    {
        const QDateTime expected(QDate(2026, 12, 12), QTime(10, 0, 5), QTimeZone::UTC);
        QCOMPARE(parseGpsTime(QStringLiteral("2026-12-12T10:00:05Z")), expected);
        QCOMPARE(parseGpsTime(QStringLiteral("20261212T100005Z")), expected);
        QCOMPARE(parseGpsTime(QStringLiteral("100005.00"), kToday), expected);
        QVERIFY(!parseGpsTime(QString()).isValid());
        QVERIFY(!parseGpsTime(QStringLiteral("garbage")).isValid());
    }

    void mergePrefersTheRawFixAndTakesTheSatellitesFromNmea()
    {
        QVariantMap raw;
        raw.insert(QStringLiteral("latitude"), 10.0);
        raw.insert(QStringLiteral("longitude"), 20.0);
        const NmeaInfo nmea = parseNmea(lines({kGga, kGsv}), kToday);
        const LocationReading r = mergeLocation(parseGpsRaw(raw), nmea);
        QVERIFY(r.fix.valid);
        QVERIFY(near(r.fix.latitude, 10.0));  // the raw fix wins
        QVERIFY(near(r.fix.altitude, 545.4));  // missing in raw, known from NMEA
        QVERIFY(near(r.fix.accuracy, 0.9 * kNmeaMetresPerHdop));
        QCOMPARE(r.satellitesInUse, 8);
        QCOMPARE(r.satellitesInView, 8);
    }

    void mergeFallsBackToNmeaAndToNoFix()
    {
        const NmeaInfo nmea = parseNmea(lines({kGga}), kToday);
        const LocationReading fromNmea = mergeLocation(LocationFix(), nmea);
        QVERIFY(fromNmea.fix.valid);
        QVERIFY(near(fromNmea.fix.latitude, 48.1173));
        const LocationReading none = mergeLocation(LocationFix(), parseNmea(lines({kGsaNoFix, kGgaNoFix}), kToday));
        QVERIFY(!none.fix.valid);
        QCOMPARE(none.satellitesInUse, 0);
    }

    // ---- the service against the fake backend ----

    void isOffByDefaultAndDoesNotTouchTheReceiver()
    {
        Rig rig;
        QVERIFY(rig.service.available());
        QVERIFY(!rig.service.enabled());
        QVERIFY(!rig.service.hasFix());
        QVERIFY(std::isnan(rig.service.latitude()));
        QVERIFY(std::isnan(rig.service.longitude()));
        QVERIFY(std::isnan(rig.service.altitude()));
        QCOMPARE(rig.service.accuracy(), -1.0);
        QCOMPARE(rig.service.satellitesInUse(), -1);
        QCOMPARE(rig.service.satellitesInView(), -1);
        QVERIFY(!rig.service.lastFixTime().isValid());
        QCOMPARE(rig.service.lastError(), QString());
        QVERIFY(rig.fake->calls.isEmpty());
        QVERIFY(!rig.fake->gnssOn());
    }

    void turningItOnEnablesTheReceiver()
    {
        Rig rig;
        QSignalSpy spy(&rig.service, &LocationService::changed);
        rig.service.setEnabled(true);
        QVERIFY(rig.service.enabled());
        QCOMPARE(rig.fake->calls, QStringList{QStringLiteral("setEnabled:1")});
        QVERIFY(rig.fake->gnssOn());
        QVERIFY(spy.count() >= 1);
        QVERIFY(!rig.service.hasFix());  // searching for satellites
        // The same request again does nothing more.
        rig.service.setEnabled(true);
        QCOMPARE(rig.fake->calls.size(), 1);
    }

    void turningItOffDisablesTheReceiverAndDropsThePosition()
    {
        Rig rig;
        rig.service.setEnabled(true);
        rig.fake->simulateReading(openSky());
        QVERIFY(rig.service.hasFix());
        rig.service.setEnabled(false);
        QVERIFY(!rig.service.enabled());
        QVERIFY(!rig.fake->gnssOn());
        QCOMPARE(rig.fake->calls, (QStringList{QStringLiteral("setEnabled:1"), QStringLiteral("setEnabled:0")}));
        QVERIFY(!rig.service.hasFix());
        QVERIFY(std::isnan(rig.service.latitude()));
        QVERIFY(std::isnan(rig.service.longitude()));
        QCOMPARE(rig.service.accuracy(), -1.0);
        QCOMPARE(rig.service.satellitesInUse(), -1);
        QCOMPARE(rig.service.satellitesInView(), -1);
        QVERIFY(!rig.service.lastFixTime().isValid());
    }

    void aFixShowsUpAndMoves()
    {
        Rig rig;
        rig.service.setEnabled(true);
        QSignalSpy spy(&rig.service, &LocationService::changed);
        rig.fake->simulateReading(openSky());
        QVERIFY(rig.service.hasFix());
        QVERIFY(near(rig.service.latitude(), 41.7151));
        QVERIFY(near(rig.service.longitude(), 44.8271));
        QVERIFY(near(rig.service.altitude(), 450.0));
        QVERIFY(near(rig.service.accuracy(), 8.0));
        QCOMPARE(rig.service.satellitesInUse(), 9);
        QCOMPARE(rig.service.satellitesInView(), 14);
        QCOMPARE(rig.service.lastFixTime(), openSky().fix.time);
        QCOMPARE(spy.count(), 1);

        // The same reading again changes nothing.
        rig.fake->simulateReading(openSky());
        QCOMPARE(spy.count(), 1);

        LocationReading moved = openSky();
        moved.fix.latitude = 41.8;
        moved.satellitesInUse = 7;
        rig.fake->simulateReading(moved);
        QCOMPARE(spy.count(), 2);
        QVERIFY(near(rig.service.latitude(), 41.8));
        QCOMPARE(rig.service.satellitesInUse(), 7);
    }

    void searchingShowsSatellitesWithoutAPosition()
    {
        Rig rig;
        rig.service.setEnabled(true);
        LocationReading searching;
        searching.satellitesInUse = 0;
        searching.satellitesInView = 11;
        rig.fake->simulateReading(searching);
        QVERIFY(!rig.service.hasFix());
        QVERIFY(std::isnan(rig.service.latitude()));
        QCOMPARE(rig.service.satellitesInUse(), 0);
        QCOMPARE(rig.service.satellitesInView(), 11);
    }

    void losingTheFixKeepsOnlyTheTime()
    {
        Rig rig;
        rig.service.setEnabled(true);
        rig.fake->simulateReading(openSky());
        rig.fake->simulateReading(LocationReading());
        QVERIFY(rig.service.enabled());
        QVERIFY(!rig.service.hasFix());
        QVERIFY(std::isnan(rig.service.latitude()));
        QVERIFY(std::isnan(rig.service.altitude()));
        QCOMPARE(rig.service.accuracy(), -1.0);
        QCOMPARE(rig.service.lastFixTime(), openSky().fix.time);
    }

    void aFixWithoutATimeGetsTheMomentItWasSeen()
    {
        Rig rig;
        rig.service.setEnabled(true);
        LocationReading r = openSky();
        r.fix.time = QDateTime();
        const QDateTime before = QDateTime::currentDateTimeUtc();
        rig.fake->simulateReading(r);
        QVERIFY(rig.service.lastFixTime().isValid());
        QVERIFY(rig.service.lastFixTime() >= before);
    }

    void nothingIsKeptWhileItIsOff()
    {
        Rig rig;
        rig.fake->simulateReading(openSky());  // the receiver is off: the fake reports nothing
        QVERIFY(!rig.service.hasFix());
        QVERIFY(std::isnan(rig.service.latitude()));
    }

    void noModemMeansUnavailable()
    {
        Rig rig;
        rig.service.setEnabled(true);
        rig.fake->simulateReading(openSky());
        QVERIFY(rig.service.hasFix());
        rig.fake->setAvailable(false);
        QVERIFY(!rig.service.available());
        QVERIFY(rig.service.enabled());  // the wish stays
        QVERIFY(!rig.service.hasFix());
        QCOMPARE(rig.service.lastError(), QString());
        // The modem comes back: the receiver is on again without another request.
        rig.fake->setAvailable(true);
        QVERIFY(rig.service.available());
        QVERIFY(rig.fake->gnssOn());
        rig.fake->simulateReading(openSky());
        QVERIFY(rig.service.hasFix());
    }

    void switchingOnWithoutAModemIsRemembered()
    {
        Rig rig;
        rig.fake->setAvailable(false);
        rig.service.setEnabled(true);
        QVERIFY(rig.service.enabled());
        QVERIFY(!rig.fake->gnssOn());
        rig.fake->setAvailable(true);
        QVERIFY(rig.fake->gnssOn());
    }

    void aRefusedRequestEndsUpInLastError()
    {
        Rig rig;
        rig.fake->failNextWith = QStringLiteral("Unauthorized");
        QSignalSpy errors(&rig.service, &LocationService::lastErrorChanged);
        rig.service.setEnabled(true);
        QCOMPARE(rig.service.lastError(), QStringLiteral("setup: Unauthorized"));
        QCOMPARE(errors.count(), 1);
        QVERIFY(!rig.fake->gnssOn());
        // The next request clears it first.
        rig.service.setEnabled(false);
        QCOMPARE(rig.service.lastError(), QString());
        QCOMPARE(errors.count(), 2);
    }

    void theSwitchIsRememberedAcrossRestarts()
    {
        {
            Rig first;
            first.service.setEnabled(true);
        }
        {
            Rig second;
            QVERIFY(second.service.enabled());
            QCOMPARE(second.fake->calls, QStringList{QStringLiteral("setEnabled:1")});  // applied at startup
            QVERIFY(second.fake->gnssOn());
            second.service.setEnabled(false);
        }
        {
            Rig third;
            QVERIFY(!third.service.enabled());
            QVERIFY(third.fake->calls.isEmpty());  // off stays off, the receiver is never touched
        }
    }
};

QTEST_GUILESS_MAIN(TstLocation)
#include "tst_location.moc"
