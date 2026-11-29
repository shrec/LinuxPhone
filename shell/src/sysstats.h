#pragma once
#include <QByteArray>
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
};

// Needs MemTotal > 0 and 0 <= MemAvailable <= MemTotal, both in kB; anything else gives valid == false.
MemInfo parseMeminfo(const QByteArray &procMeminfo);
