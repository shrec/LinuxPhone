#include "locationservice.h"
#include <cmath>
#include <QSettings>
#include "modemlocationbackend.h"

static const char kEnabledKey[] = "locationEnabled";

template <typename T>
static bool assign(T &field, const T &value)
{
    if (field == value)
        return false;
    field = value;
    return true;
}

// NaN is "unknown" and equal to itself, so an unchanged unknown value does not count as a change.
static bool assignDouble(double &field, double value)
{
    if ((std::isnan(field) && std::isnan(value)) || field == value)
        return false;
    field = value;
    return true;
}

// The shell's settings (revive/shell), opened for one read or write like the other services do.
static bool loadEnabled()
{
    const QSettings settings(QStringLiteral("revive"), QStringLiteral("shell"));
    return settings.value(QLatin1String(kEnabledKey), false).toBool();
}

static void saveEnabled(bool on)
{
    QSettings(QStringLiteral("revive"), QStringLiteral("shell")).setValue(QLatin1String(kEnabledKey), on);
}

LocationService::LocationService(QObject *parent) : LocationService(createLocationBackend(), parent) {}

LocationService::LocationService(std::unique_ptr<LocationBackend> backend, QObject *parent)
    : QObject(parent), m_backend(std::move(backend))
{
    m_enabled = loadEnabled();  // off until the user says so
    m_backend->start([this](const LocationState &state) { onState(state); },
                     [this](const QString &error) { setLastError(error); });
    if (m_enabled)
        m_backend->setEnabled(true);  // applied now, or as soon as the modem appears
}

void LocationService::setLastError(const QString &error)
{
    if (assign(m_lastError, error))
        emit lastErrorChanged();
}

void LocationService::setEnabled(bool on)
{
    setLastError(QString());
    if (on == m_enabled)
        return;
    m_enabled = on;
    saveEnabled(on);
    if (!on) {
        // Nothing of the position outlives the switch.
        m_hasFix = false;
        m_latitude = m_longitude = m_altitude = std::numeric_limits<double>::quiet_NaN();
        m_accuracy = -1.0;
        m_satellitesInUse = m_satellitesInView = -1;
        m_lastFixTime = QDateTime();
    }
    emit changed();
    m_backend->setEnabled(on);
}

void LocationService::onState(const LocationState &state)
{
    bool diff = assign(m_available, state.available);
    if (m_enabled) {
        const LocationFix &fix = state.reading.fix;
        diff |= assign(m_satellitesInUse, state.reading.satellitesInUse);
        diff |= assign(m_satellitesInView, state.reading.satellitesInView);
        if (fix.valid) {
            const bool moved = !m_hasFix || m_latitude != fix.latitude || m_longitude != fix.longitude;
            diff |= assign(m_hasFix, true);
            diff |= assignDouble(m_latitude, fix.latitude);
            diff |= assignDouble(m_longitude, fix.longitude);
            diff |= assignDouble(m_altitude, fix.altitude);
            diff |= assignDouble(m_accuracy, fix.accuracy);
            // The receiver's own time when it gave one, else the moment the position was first seen.
            if (fix.time.isValid())
                diff |= assign(m_lastFixTime, fix.time);
            else if (moved)
                diff |= assign(m_lastFixTime, QDateTime::currentDateTimeUtc());
        } else {
            // No fix (yet, or any more): the old position is not current. The time of the last fix stays.
            diff |= assign(m_hasFix, false);
            diff |= assignDouble(m_latitude, std::numeric_limits<double>::quiet_NaN());
            diff |= assignDouble(m_longitude, std::numeric_limits<double>::quiet_NaN());
            diff |= assignDouble(m_altitude, std::numeric_limits<double>::quiet_NaN());
            diff |= assignDouble(m_accuracy, -1.0);
        }
    }
    if (diff)
        emit changed();
}
