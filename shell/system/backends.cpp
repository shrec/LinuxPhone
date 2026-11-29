#include "backends.h"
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

ProcSystemStatsBackend::ProcSystemStatsBackend(const QString &procRoot) : m_root(procRoot) {}

static QByteArray readWhole(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();  // /proc files report size 0; readAll reads until EOF
}

CpuTimes ProcSystemStatsBackend::readCpuTimes() { return parseCpuTimes(readWhole(m_root + QStringLiteral("/stat"))); }

MemInfo ProcSystemStatsBackend::readMemInfo() { return parseMeminfo(readWhole(m_root + QStringLiteral("/meminfo"))); }

std::unique_ptr<BatteryBackend> createBatteryBackend(const DeviceProfile &profile, const QString &powerSupplyRoot)
{
    if (!profile.batteryBackend.isEmpty() && profile.batteryBackend != QLatin1String("power_supply"))
        qWarning() << "unknown battery backend" << profile.batteryBackend << "- using power_supply";
    return std::make_unique<PowerSupplyBatteryBackend>(powerSupplyRoot, profile.batteryName);
}

std::unique_ptr<SystemStatsBackend> createSystemStatsBackend(const DeviceProfile &profile, const QString &procRoot)
{
    if (!profile.statsBackend.isEmpty() && profile.statsBackend != QLatin1String("proc"))
        qWarning() << "unknown stats backend" << profile.statsBackend << "- using proc";
    return std::make_unique<ProcSystemStatsBackend>(procRoot);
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
