#pragma once
#include <limits>
#include <QByteArray>
#include <QList>
#include <QString>
#include <QtGlobal>

// Pure parsers for /proc/stat and /proc/meminfo. Qt6::Core only; no file access here.

// Aggregate CPU time counters ("cpu " line of /proc/stat), in clock ticks.
struct CpuTimes {
    quint64 total = 0;  // user + nice + system + idle + iowait + irq + softirq + steal
    quint64 idle = 0;   // idle + iowait
    bool valid = false;
};

// The first "cpu " line (all cores). Needs at least user, nice, system and idle; any non-numeric
// field among the first eight, a missing line or empty input gives valid == false.
CpuTimes parseCpuTimes(const QByteArray &procStat);

// Busy share between two samples as 0-100, or -1 when either is invalid, no time has passed or the
// counters went backwards.
int cpuBusyPercent(const CpuTimes &prev, const CpuTimes &cur);

// Memory in use = MemTotal - MemAvailable.
struct MemInfo {
    bool valid = false;
    qint64 totalKiB = 0;
    qint64 availableKiB = 0;
    int totalMiB = 0;
    int usedMiB = 0;
    int usedPercent = 0;  // 0-100
    int availableMiB = 0;
    // Swap: SwapTotal and SwapFree when /proc/meminfo has both, else all 0 (no swap).
    qint64 swapTotalKiB = 0;
    qint64 swapFreeKiB = 0;
    int swapTotalMiB = 0;
    int swapUsedMiB = 0;
};

// Needs MemTotal > 0 and 0 <= MemAvailable <= MemTotal, both in kB; anything else gives valid == false.
// A missing or malformed swap line only leaves the swap fields 0.
MemInfo parseMeminfo(const QByteArray &procMeminfo);

// One "cpuN" line of /proc/stat. Offline cores have no line.
struct CpuCoreTimes {
    int id = -1;
    CpuTimes times;
};

// Every "cpu0", "cpu1" ... line (not the aggregate "cpu " line), in file order. A malformed line is skipped.
QList<CpuCoreTimes> parseCoreTimes(const QByteArray &procStat);

// A sysfs number times `scale` (e.g. 1e-6 for micro volts); NaN when the text is empty or not a number.
double parseScaledNumber(const QByteArray &text, double scale);

// A thermal zone: /sys/class/thermal/thermal_zoneN/type and temp (milli degrees Celsius).
struct ThermalZone {
    QString name;  // the zone's type, e.g. "cpu0-thermal"
    double tempC = std::numeric_limits<double>::quiet_NaN();
};

// "36500\n" -> 36.5; NaN when unreadable. Values at or below -100 degrees or above 300 degrees are not
// believable (a zone that reports garbage) and also give NaN.
double parseThermalTempC(const QByteArray &sysfsTemp);

// What the power supply reports beyond the percentage; every field is NaN / empty when missing.
struct BatteryDetail {
    bool valid = false;  // a battery supply exists
    QString status;      // "Charging", "Discharging", "Full", "Not charging" ...; "" unknown
    double voltageV = std::numeric_limits<double>::quiet_NaN();
    double currentMA = std::numeric_limits<double>::quiet_NaN();  // negative while discharging (as reported)
};

// One core as shown by the dashboard.
struct CpuCoreInfo {
    int id = -1;
    int percent = -1;      // busy share over the last interval, -1 until two samples exist
    int freqMHz = -1;      // scaling_cur_freq, -1 when unreadable
    int maxFreqMHz = -1;   // cpuinfo_max_freq, -1 when unreadable
    bool online = true;
};

// Busy share per core between two samples; the result has one entry per core of `cur`, -1 where the core
// has no valid previous sample.
QList<int> coreBusyPercents(const QList<CpuCoreTimes> &prev, const QList<CpuCoreTimes> &cur);
