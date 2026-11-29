#include "batteryservice.h"
#include <QtNumeric>
#include "backends.h"

static const int kBatteryIntervalMs = 10000;
static const int kChargerIntervalMs = 2000;

BatteryService::BatteryService(QObject *parent)
    : QObject(parent), m_backend(createBatteryBackend(systemDeviceProfile())), m_temperatureC(qQNaN())
{
    m_batteryTimer.setInterval(kBatteryIntervalMs);
    connect(&m_batteryTimer, &QTimer::timeout, this, &BatteryService::pollBattery);
    m_batteryTimer.start();
    m_chargerTimer.setInterval(kChargerIntervalMs);
    connect(&m_chargerTimer, &QTimer::timeout, this, &BatteryService::pollCharger);
    m_chargerTimer.start();
    pollBattery();
}

BatteryService::~BatteryService() = default;

void BatteryService::pollBattery()
{
    const Battery b = m_backend->read();
    m_chargerOnline = m_backend->chargerOnline();

    const int percent = b.percent;
    const bool charging = percent >= 0 && (b.charging || m_chargerOnline);
    const bool full = percent >= 0 && b.full;
    const bool present = percent >= 0 && b.present;
    const double temperature = (percent >= 0 && b.hasTemperature) ? b.temperatureC : qQNaN();

    const bool sameTemperature = (qIsNaN(temperature) && qIsNaN(m_temperatureC)) || temperature == m_temperatureC;
    if (percent == m_percent && charging == m_charging && full == m_full && present == m_present && sameTemperature)
        return;
    m_percent = percent;
    m_charging = charging;
    m_full = full;
    m_present = present;
    m_temperatureC = temperature;
    emit changed();
}

void BatteryService::pollCharger()
{
    if (m_backend->chargerOnline() != m_chargerOnline)
        pollBattery();
}
