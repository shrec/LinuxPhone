#pragma once
#include <memory>
#include <QString>
#include "backend.h"
#include "deviceprofile.h"

// Generic Linux backends and the factories that pick one from the device profile.

// sysfs power_supply tree: the supply called `name`, else the first of type Battery.
class PowerSupplyBatteryBackend : public BatteryBackend {
public:
    explicit PowerSupplyBatteryBackend(const QString &root, const QString &name = QString());
    QString id() const override { return QStringLiteral("power_supply"); }
    Battery read() override;
    bool chargerOnline() override;

private:
    QString m_root;
    QString m_name;
};

// /proc/stat and /proc/meminfo under `procRoot`.
class ProcSystemStatsBackend : public SystemStatsBackend {
public:
    explicit ProcSystemStatsBackend(const QString &procRoot);
    QString id() const override { return QStringLiteral("proc"); }
    CpuTimes readCpuTimes() override;
    MemInfo readMemInfo() override;

private:
    QString m_root;
};

// profile.batteryBackend: "" or "power_supply". An unknown id logs a warning and falls back to it.
std::unique_ptr<BatteryBackend> createBatteryBackend(const DeviceProfile &profile,
                                                     const QString &powerSupplyRoot = QStringLiteral("/sys/class/power_supply"));

// profile.statsBackend: "" or "proc". An unknown id logs a warning and falls back to it.
std::unique_ptr<SystemStatsBackend> createSystemStatsBackend(const DeviceProfile &profile,
                                                             const QString &procRoot = QStringLiteral("/proc"));

// A backlight directory under /sys/class/backlight.
struct BacklightDevice {
    QString name;  // directory name, e.g. "ae94000.dsi.0"
    QString dir;   // full path
    int max = 0;   // max_brightness; 0 = no device found
    bool isValid() const { return max > 0; }
};

// The backlight called `name` under `root`; when `name` is empty or not a usable device, the first
// device (in name order) with a readable max_brightness > 0. An invalid BacklightDevice when none.
BacklightDevice findBacklightDevice(const QString &root, const QString &name = QString());

// A sysfs attribute as a number; -1 when missing or malformed.
int readSysfsInt(const QString &path);

// The device profile of this machine (deviceProfilePath()); a broken file logs a warning and gives an
// empty profile, i.e. everything auto-detected.
DeviceProfile systemDeviceProfile();
