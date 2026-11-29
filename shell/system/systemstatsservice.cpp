#include "systemstatsservice.h"
#include "backends.h"

static const int kSampleIntervalMs = 2000;

SystemStatsService::SystemStatsService(QObject *parent)
    : QObject(parent), m_backend(createSystemStatsBackend(systemDeviceProfile()))
{
    m_timer.setInterval(kSampleIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &SystemStatsService::sample);
    m_timer.start();
    sample();
}

SystemStatsService::~SystemStatsService() = default;

void SystemStatsService::sample()
{
    const CpuTimes cur = m_backend->readCpuTimes();
    const int cpu = cpuBusyPercent(m_prevCpu, cur);
    m_prevCpu = cur;

    const MemInfo mem = m_backend->readMemInfo();
    const int memPercent = mem.valid ? mem.usedPercent : -1;
    const int memUsed = mem.valid ? mem.usedMiB : -1;
    const int memTotal = mem.valid ? mem.totalMiB : -1;

    if (cpu == m_cpuPercent && memPercent == m_memUsedPercent && memUsed == m_memUsedMiB && memTotal == m_memTotalMiB)
        return;
    m_cpuPercent = cpu;
    m_memUsedPercent = memPercent;
    m_memUsedMiB = memUsed;
    m_memTotalMiB = memTotal;
    emit changed();
}
