#pragma once
#include <memory>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>
#include "backend.h"
#include "sysstats.h"

// QML: `import Revive.System`, then SystemStats.cpuPercent etc. Sampled every 2 s; the CPU figure is
// the busy share over the last interval (all cores), so it needs two samples and is -1 until then.
class SystemStatsService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SystemStats)
    QML_SINGLETON
    Q_PROPERTY(int cpuPercent READ cpuPercent NOTIFY changed)          // 0-100, -1 until known
    Q_PROPERTY(int memUsedPercent READ memUsedPercent NOTIFY changed)  // 0-100, -1 when unknown
    Q_PROPERTY(int memUsedMiB READ memUsedMiB NOTIFY changed)          // MemTotal - MemAvailable, -1 when unknown
    Q_PROPERTY(int memTotalMiB READ memTotalMiB NOTIFY changed)        // -1 when unknown
public:
    explicit SystemStatsService(QObject *parent = nullptr);
    ~SystemStatsService() override;

    int cpuPercent() const { return m_cpuPercent; }
    int memUsedPercent() const { return m_memUsedPercent; }
    int memUsedMiB() const { return m_memUsedMiB; }
    int memTotalMiB() const { return m_memTotalMiB; }

signals:
    void changed();

private:
    void sample();

    std::unique_ptr<SystemStatsBackend> m_backend;
    CpuTimes m_prevCpu;
    int m_cpuPercent = -1;
    int m_memUsedPercent = -1;
    int m_memUsedMiB = -1;
    int m_memTotalMiB = -1;
    QTimer m_timer;
};
