#pragma once
#include <memory>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include "backend.h"
#include "sysstats.h"

// QML: `import Revive.System`, then SystemStats.cpuPercent etc. Sampled every 2 s; the CPU figure is
// the busy share over the last interval (all cores), so it needs two samples and is -1 until then.
//
// The system dashboard also wants the detail: per-core load and frequency, thermal zones, memory
// available and swap, the battery's voltage and current, and whether a Bluetooth controller exists. That
// is only read while `active` is true (the dashboard is open), and then every second.
class SystemStatsService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SystemStats)
    QML_SINGLETON
    Q_PROPERTY(int cpuPercent READ cpuPercent NOTIFY changed)          // 0-100, -1 until known
    Q_PROPERTY(int memUsedPercent READ memUsedPercent NOTIFY changed)  // 0-100, -1 when unknown
    Q_PROPERTY(int memUsedMiB READ memUsedMiB NOTIFY changed)          // MemTotal - MemAvailable, -1 when unknown
    Q_PROPERTY(int memTotalMiB READ memTotalMiB NOTIFY changed)        // -1 when unknown
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)  // read the detail below, every second
    // ---- detail, current while `active` ----
    Q_PROPERTY(int memAvailableMiB READ memAvailableMiB NOTIFY detailChanged)  // MemAvailable, -1 when unknown
    Q_PROPERTY(int swapTotalMiB READ swapTotalMiB NOTIFY detailChanged)        // 0 without swap, -1 when unknown
    Q_PROPERTY(int swapUsedMiB READ swapUsedMiB NOTIFY detailChanged)          // -1 when unknown
    Q_PROPERTY(int coreCount READ coreCount NOTIFY detailChanged)              // cores listed, offline ones included
    // One map per core: id, percent (-1 until two samples), freqMHz (-1 unknown), maxFreqMHz, online.
    Q_PROPERTY(QVariantList cores READ cores NOTIFY detailChanged)
    // One map per thermal zone: name, tempC (NaN when the zone has no reading).
    Q_PROPERTY(QVariantList thermalZones READ thermalZones NOTIFY detailChanged)
    Q_PROPERTY(bool batteryDetailAvailable READ batteryDetailAvailable NOTIFY detailChanged)  // the power supply was found
    Q_PROPERTY(QString batteryStatus READ batteryStatus NOTIFY detailChanged)    // "Charging", "Discharging" ... or ""
    Q_PROPERTY(double batteryVoltageV READ batteryVoltageV NOTIFY detailChanged)    // NaN when the supply has no voltage_now
    Q_PROPERTY(double batteryCurrentMA READ batteryCurrentMA NOTIFY detailChanged)  // NaN when the supply has no current_now
    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY detailChanged)   // /sys/class/bluetooth has a controller
public:
    explicit SystemStatsService(QObject *parent = nullptr);
    ~SystemStatsService() override;

    int cpuPercent() const { return m_cpuPercent; }
    int memUsedPercent() const { return m_memUsedPercent; }
    int memUsedMiB() const { return m_memUsedMiB; }
    int memTotalMiB() const { return m_memTotalMiB; }

    bool active() const { return m_active; }
    // True while the dashboard is open: samples every second and reads the detail. False: every 2 s, no detail.
    void setActive(bool active);

    int memAvailableMiB() const { return m_memAvailableMiB; }
    int swapTotalMiB() const { return m_swapTotalMiB; }
    int swapUsedMiB() const { return m_swapUsedMiB; }
    int coreCount() const { return int(m_cores.size()); }
    QVariantList cores() const { return m_cores; }
    QVariantList thermalZones() const { return m_thermalZones; }
    bool batteryDetailAvailable() const { return m_battery.valid; }
    QString batteryStatus() const { return m_battery.status; }
    double batteryVoltageV() const { return m_battery.voltageV; }
    double batteryCurrentMA() const { return m_battery.currentMA; }
    bool bluetoothPresent() const { return m_bluetooth; }

signals:
    void changed();
    void activeChanged();
    void detailChanged();

private:
    void sample();
    void sampleDetail(const MemInfo &mem);

    std::unique_ptr<SystemStatsBackend> m_backend;
    CpuTimes m_prevCpu;
    int m_cpuPercent = -1;
    int m_memUsedPercent = -1;
    int m_memUsedMiB = -1;
    int m_memTotalMiB = -1;
    QTimer m_timer;

    bool m_active = false;
    QList<CpuCoreTimes> m_prevCores;
    int m_memAvailableMiB = -1;
    int m_swapTotalMiB = -1;
    int m_swapUsedMiB = -1;
    QVariantList m_cores;
    QVariantList m_thermalZones;
    BatteryDetail m_battery;
    bool m_bluetooth = false;
};
