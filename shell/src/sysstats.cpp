#include "sysstats.h"
#include <QList>

CpuTimes parseCpuTimes(const QByteArray &procStat)
{
    const QList<QByteArray> lines = procStat.split('\n');
    for (const QByteArray &raw : lines) {
        const QByteArray line = raw.trimmed();
        // "cpu" followed by whitespace is the aggregate; "cpu0", "cpu1"... are single cores.
        if (!line.startsWith("cpu") || line.size() < 4 || (line.at(3) != ' ' && line.at(3) != '\t'))
            continue;
        const QList<QByteArray> parts = line.simplified().split(' ');
        if (parts.size() < 5)
            return CpuTimes();
        const int fields = qMin<int>(parts.size() - 1, 8);
        quint64 total = 0;
        quint64 idle = 0;
        for (int i = 0; i < fields; ++i) {
            bool ok = false;
            const quint64 v = parts.at(i + 1).toULongLong(&ok);
            if (!ok)
                return CpuTimes();
            total += v;
            if (i == 3 || i == 4)  // idle, iowait
                idle += v;
        }
        CpuTimes t;
        t.total = total;
        t.idle = idle;
        t.valid = true;
        return t;
    }
    return CpuTimes();
}

int cpuBusyPercent(const CpuTimes &prev, const CpuTimes &cur)
{
    if (!prev.valid || !cur.valid || cur.total <= prev.total || cur.idle < prev.idle)
        return -1;
    const quint64 dTotal = cur.total - prev.total;
    const quint64 dIdle = cur.idle - prev.idle;
    if (dIdle > dTotal)
        return -1;
    const quint64 busy = dTotal - dIdle;
    return int((busy * 200 + dTotal) / (dTotal * 2));  // rounded
}

// "  12345 kB" -> 12345; a unit other than kB, or anything non-numeric, fails.
static bool parseKiB(const QByteArray &text, qint64 *out)
{
    const QList<QByteArray> parts = text.simplified().split(' ');
    if (parts.isEmpty() || parts.size() > 2)
        return false;
    if (parts.size() == 2 && parts.at(1) != "kB")
        return false;
    bool ok = false;
    const qint64 v = parts.at(0).toLongLong(&ok);
    if (!ok)
        return false;
    *out = v;
    return true;
}

MemInfo parseMeminfo(const QByteArray &procMeminfo)
{
    qint64 total = -1;
    qint64 available = -1;
    const QList<QByteArray> lines = procMeminfo.split('\n');
    for (const QByteArray &raw : lines) {
        const int colon = raw.indexOf(':');
        if (colon < 0)
            continue;
        const QByteArray key = raw.left(colon).trimmed();
        if (key != "MemTotal" && key != "MemAvailable")
            continue;
        qint64 v = 0;
        if (!parseKiB(raw.mid(colon + 1), &v))
            return MemInfo();
        (key == "MemTotal" ? total : available) = v;
    }
    if (total <= 0 || available < 0 || available > total)
        return MemInfo();

    MemInfo m;
    m.valid = true;
    m.totalKiB = total;
    m.availableKiB = available;
    const qint64 used = total - available;
    m.totalMiB = int((total + 512) / 1024);
    m.usedMiB = int((used + 512) / 1024);
    m.usedPercent = int((used * 200 + total) / (total * 2));  // rounded
    return m;
}
