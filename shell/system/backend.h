#pragma once
#include <QString>
#include "status.h"
#include "sysstats.h"

// Abstract backends of the Revive.System capabilities. A backend only knows how to read the device
// (synchronously, cheaply, never throwing); polling, change detection and the QML API live in the
// front classes (batteryservice.h, systemstatsservice.h). A new device implements these interfaces
// and registers its id in backends.cpp, or only adds a profile entry (see docs/SYSTEM-API.md).

class BatteryBackend {
public:
    virtual ~BatteryBackend() = default;
    virtual QString id() const = 0;
    // Current battery state; percent == -1 when there is no readable battery.
    virtual Battery read() = 0;
    // True while an external power source (charger, USB, dock) is connected. Cheap: polled often.
    virtual bool chargerOnline() = 0;
};

class SystemStatsBackend {
public:
    virtual ~SystemStatsBackend() = default;
    virtual QString id() const = 0;
    virtual CpuTimes readCpuTimes() = 0;  // valid == false when unreadable
    virtual MemInfo readMemInfo() = 0;    // valid == false when unreadable
};
