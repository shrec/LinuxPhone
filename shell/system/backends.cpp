#include "backends.h"
#include <algorithm>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QStringList>

PowerSupplyBatteryBackend::PowerSupplyBatteryBackend(const QString &root, const QString &name)
    : m_root(root), m_name(name)
{
}

Battery PowerSupplyBatteryBackend::read() { return readBattery(m_root, m_name); }

bool PowerSupplyBatteryBackend::chargerOnline() { return externalPowerOnline(m_root); }

ProcSystemStatsBackend::ProcSystemStatsBackend(const QString &procRoot, const QString &sysRoot, const QString &batteryName)
    : m_root(procRoot), m_sysRoot(sysRoot), m_batteryName(batteryName)
{
}

static QByteArray readWhole(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();  // /proc files report size 0; readAll reads until EOF
}

CpuTimes ProcSystemStatsBackend::readCpuTimes() { return parseCpuTimes(readWhole(m_root + QStringLiteral("/stat"))); }

MemInfo ProcSystemStatsBackend::readMemInfo() { return parseMeminfo(readWhole(m_root + QStringLiteral("/meminfo"))); }

QList<CpuCoreTimes> ProcSystemStatsBackend::readCoreTimes() { return parseCoreTimes(readWhole(m_root + QStringLiteral("/stat"))); }

// "cpu12" -> 12, "thermal_zone3" -> 3; -1 when there is no number after the prefix.
static int numberAfter(const QString &name, const QString &prefix)
{
    bool ok = false;
    const int n = name.mid(prefix.size()).toInt(&ok);
    return ok && n >= 0 ? n : -1;
}

QList<CpuCoreInfo> ProcSystemStatsBackend::readCoreFrequencies()
{
    const QDir dir(m_sysRoot + QStringLiteral("/devices/system/cpu"));
    const QStringList names = dir.entryList(QStringList{QStringLiteral("cpu[0-9]*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::NoSort);
    QList<CpuCoreInfo> cores;
    for (const QString &name : names) {
        const int id = numberAfter(name, QStringLiteral("cpu"));
        if (id < 0)
            continue;
        const QString base = dir.filePath(name);
        CpuCoreInfo c;
        c.id = id;
        // cpu0 has no `online` file (it cannot be switched off); a core is offline when the file says 0.
        const QByteArray online = readWhole(base + QStringLiteral("/online")).trimmed();
        c.online = online != "0";
        if (c.online) {
            const int cur = readSysfsInt(base + QStringLiteral("/cpufreq/scaling_cur_freq"));  // kHz
            const int max = readSysfsInt(base + QStringLiteral("/cpufreq/cpuinfo_max_freq"));
            c.freqMHz = cur >= 0 ? (cur + 500) / 1000 : -1;
            c.maxFreqMHz = max >= 0 ? (max + 500) / 1000 : -1;
        }
        cores.append(c);
    }
    std::sort(cores.begin(), cores.end(), [](const CpuCoreInfo &a, const CpuCoreInfo &b) { return a.id < b.id; });
    return cores;
}

QList<ThermalZone> ProcSystemStatsBackend::readThermalZones()
{
    const QDir dir(m_sysRoot + QStringLiteral("/class/thermal"));
    QStringList names = dir.entryList(QStringList{QStringLiteral("thermal_zone[0-9]*")}, QDir::AllEntries | QDir::NoDotAndDotDot, QDir::NoSort);
    const QString prefix = QStringLiteral("thermal_zone");
    std::sort(names.begin(), names.end(), [&prefix](const QString &a, const QString &b) {
        return numberAfter(a, prefix) < numberAfter(b, prefix);
    });
    QList<ThermalZone> zones;
    for (const QString &name : std::as_const(names)) {
        const QString base = dir.filePath(name);
        ThermalZone z;
        z.name = QString::fromUtf8(readWhole(base + QStringLiteral("/type")).trimmed());
        if (z.name.isEmpty())
            z.name = name;
        z.tempC = parseThermalTempC(readWhole(base + QStringLiteral("/temp")));
        zones.append(z);
    }
    return zones;
}

BatteryDetail ProcSystemStatsBackend::readBatteryDetail()
{
    const QDir dir(m_sysRoot + QStringLiteral("/class/power_supply"));
    QStringList names = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    // The supply the profile names first, then the others in name order; the first of type Battery wins
    // (the named one counts without looking at its type, like Battery does).
    QString chosen;
    if (!m_batteryName.isEmpty() && names.contains(m_batteryName)) {
        chosen = m_batteryName;
    } else {
        for (const QString &name : std::as_const(names)) {
            if (readWhole(dir.filePath(name) + QStringLiteral("/type")).trimmed() == "Battery") {
                chosen = name;
                break;
            }
        }
    }
    BatteryDetail d;
    if (chosen.isEmpty())
        return d;
    const QString base = dir.filePath(chosen);
    d.valid = true;
    d.status = QString::fromUtf8(readWhole(base + QStringLiteral("/status")).trimmed());
    d.voltageV = parseScaledNumber(readWhole(base + QStringLiteral("/voltage_now")), 1e-6);   // micro volts
    d.currentMA = parseScaledNumber(readWhole(base + QStringLiteral("/current_now")), 1e-3);  // micro amps
    return d;
}

bool ProcSystemStatsBackend::bluetoothPresent()
{
    const QDir dir(m_sysRoot + QStringLiteral("/class/bluetooth"));
    return !dir.entryList(QStringList{QStringLiteral("hci*")}, QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty();
}

std::unique_ptr<BatteryBackend> createBatteryBackend(const DeviceProfile &profile, const QString &powerSupplyRoot)
{
    if (!profile.batteryBackend.isEmpty() && profile.batteryBackend != QLatin1String("power_supply"))
        qWarning() << "unknown battery backend" << profile.batteryBackend << "- using power_supply";
    return std::make_unique<PowerSupplyBatteryBackend>(powerSupplyRoot, profile.batteryName);
}

std::unique_ptr<SystemStatsBackend> createSystemStatsBackend(const DeviceProfile &profile, const QString &procRoot,
                                                             const QString &sysRoot)
{
    if (!profile.statsBackend.isEmpty() && profile.statsBackend != QLatin1String("proc"))
        qWarning() << "unknown stats backend" << profile.statsBackend << "- using proc";
    return std::make_unique<ProcSystemStatsBackend>(procRoot, sysRoot, profile.batteryName);
}

int readSysfsInt(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    bool ok = false;
    const int value = f.readAll().trimmed().toInt(&ok);
    return ok ? value : -1;
}

BacklightDevice findBacklightDevice(const QString &root, const QString &name)
{
    const QDir dir(root);
    QStringList names = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    // The configured device first; an unknown or unusable name falls back to the name-ordered scan.
    if (!name.isEmpty() && names.contains(name)) {
        names.removeAll(name);
        names.prepend(name);
    }
    for (const QString &candidate : std::as_const(names)) {
        const QString path = dir.filePath(candidate);
        const int max = readSysfsInt(path + QStringLiteral("/max_brightness"));
        if (max <= 0)
            continue;
        BacklightDevice d;
        d.name = candidate;
        d.dir = path;
        d.max = max;
        return d;
    }
    return BacklightDevice();
}

DeviceProfile systemDeviceProfile()
{
    QString error;
    const QString path = deviceProfilePath();
    const DeviceProfile p = loadDeviceProfile(path, &error);
    if (!error.isEmpty())
        qWarning() << "device profile" << path << "ignored:" << error;
    return p;
}
