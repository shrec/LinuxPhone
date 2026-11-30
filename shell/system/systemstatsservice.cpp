#include "systemstatsservice.h"
#include <cmath>
#include <QVariantMap>
#include "backends.h"

static const int kSampleIntervalMs = 2000;
static const int kActiveSampleIntervalMs = 1000;  // the dashboard is open

// Equal, with NaN equal to NaN (an unknown value must not look like a change).
static bool sameDouble(double a, double b)
{
    if (std::isnan(a) && std::isnan(b))
        return true;
    return a == b;
}

// Same thermal zones (name and temperature); QVariant(NaN) != QVariant(NaN), so compare the numbers here.
static bool sameZones(const QVariantList &a, const QVariantList &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const QVariantMap x = a.at(i).toMap();
        const QVariantMap y = b.at(i).toMap();
        if (x.value(QStringLiteral("name")) != y.value(QStringLiteral("name")))
            return false;
        if (!sameDouble(x.value(QStringLiteral("tempC")).toDouble(), y.value(QStringLiteral("tempC")).toDouble()))
            return false;
    }
    return true;
}

SystemStatsService::SystemStatsService(QObject *parent)
    : QObject(parent), m_backend(createSystemStatsBackend(systemDeviceProfile()))
{
    m_timer.setInterval(kSampleIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &SystemStatsService::sample);
    m_timer.start();
    sample();
}

SystemStatsService::~SystemStatsService() = default;

void SystemStatsService::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    m_prevCores.clear();  // the per-core percent needs two fresh samples
    m_timer.setInterval(active ? kActiveSampleIntervalMs : kSampleIntervalMs);
    emit activeChanged();
    if (active)
        sampleDetail(m_backend->readMemInfo());  // the figures that need no interval show up at once
}

void SystemStatsService::sample()
{
    const CpuTimes cur = m_backend->readCpuTimes();
    const int cpu = cpuBusyPercent(m_prevCpu, cur);
    m_prevCpu = cur;

    const MemInfo mem = m_backend->readMemInfo();
    const int memPercent = mem.valid ? mem.usedPercent : -1;
    const int memUsed = mem.valid ? mem.usedMiB : -1;
    const int memTotal = mem.valid ? mem.totalMiB : -1;

    if (m_active)
        sampleDetail(mem);

    if (cpu == m_cpuPercent && memPercent == m_memUsedPercent && memUsed == m_memUsedMiB && memTotal == m_memTotalMiB)
        return;
    m_cpuPercent = cpu;
    m_memUsedPercent = memPercent;
    m_memUsedMiB = memUsed;
    m_memTotalMiB = memTotal;
    emit changed();
}

// The dashboard's figures: per-core load and frequency, thermal zones, available memory and swap, the
// battery's voltage and current, Bluetooth. Only runs while `active`.
void SystemStatsService::sampleDetail(const MemInfo &mem)
{
    const int memAvailable = mem.valid ? mem.availableMiB : -1;
    const int swapTotal = mem.valid ? mem.swapTotalMiB : -1;
    const int swapUsed = mem.valid ? mem.swapUsedMiB : -1;

    // Load per core from /proc/stat, frequency per core from cpufreq. A core without cpufreq data still
    // shows its load; with no sysfs at all the cores come from /proc/stat alone.
    const QList<CpuCoreTimes> times = m_backend->readCoreTimes();
    const QList<int> percents = coreBusyPercents(m_prevCores, times);
    m_prevCores = times;
    QList<CpuCoreInfo> infos = m_backend->readCoreFrequencies();
    if (infos.isEmpty()) {
        for (const CpuCoreTimes &t : times) {
            CpuCoreInfo c;
            c.id = t.id;
            infos.append(c);
        }
    }
    QVariantList cores;
    for (const CpuCoreInfo &c : std::as_const(infos)) {
        int percent = -1;
        for (int i = 0; i < times.size(); ++i) {
            if (times.at(i).id == c.id) {
                percent = percents.at(i);
                break;
            }
        }
        QVariantMap m;
        m.insert(QStringLiteral("id"), c.id);
        m.insert(QStringLiteral("percent"), percent);
        m.insert(QStringLiteral("freqMHz"), c.freqMHz);
        m.insert(QStringLiteral("maxFreqMHz"), c.maxFreqMHz);
        m.insert(QStringLiteral("online"), c.online);
        cores.append(m);
    }

    QVariantList zones;
    const QList<ThermalZone> zoneList = m_backend->readThermalZones();
    for (const ThermalZone &z : zoneList) {
        QVariantMap m;
        m.insert(QStringLiteral("name"), z.name);
        m.insert(QStringLiteral("tempC"), z.tempC);
        zones.append(m);
    }

    const BatteryDetail battery = m_backend->readBatteryDetail();
    const bool bluetooth = m_backend->bluetoothPresent();

    const bool same = memAvailable == m_memAvailableMiB && swapTotal == m_swapTotalMiB && swapUsed == m_swapUsedMiB
        && cores == m_cores && sameZones(zones, m_thermalZones) && battery.valid == m_battery.valid
        && battery.status == m_battery.status && sameDouble(battery.voltageV, m_battery.voltageV)
        && sameDouble(battery.currentMA, m_battery.currentMA) && bluetooth == m_bluetooth;
    if (same)
        return;
    m_memAvailableMiB = memAvailable;
    m_swapTotalMiB = swapTotal;
    m_swapUsedMiB = swapUsed;
    m_cores = cores;
    m_thermalZones = zones;
    m_battery = battery;
    m_bluetooth = bluetooth;
    emit detailChanged();
}
