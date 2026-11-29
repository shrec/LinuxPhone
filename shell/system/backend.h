#pragma once
#include <functional>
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

// Display: the backlight (raw device units) and the power state of the screen. Throttling, the 5%
// floor and the percent maths live in the front class (displayservice.h).
class DisplayBackend {
public:
    virtual ~DisplayBackend() = default;
    virtual QString id() const = 0;
    // Largest raw brightness; 0 when the device has no usable backlight.
    virtual int maxBrightness() const = 0;
    // Current raw brightness; -1 when unreadable.
    virtual int readBrightness() = 0;
    // Sets the raw brightness. Asynchronous and fire-and-forget: a failure is logged, never thrown.
    virtual void writeBrightness(int value) = 0;
    // Switches the screen on or off (DPMS). Asynchronous, fire-and-forget.
    virtual void setScreenPower(bool on) = 0;
};

// Restart and power off. Asynchronous: `done` is called later from the event loop with an empty
// string on success or the error text.
class PowerBackend {
public:
    virtual ~PowerBackend() = default;
    virtual QString id() const = 0;
    virtual void reboot(std::function<void(const QString &error)> done) = 0;
    virtual void powerOff(std::function<void(const QString &error)> done) = 0;
};

// Hardware keys. Read-only: a backend must never grab the devices, so the compositor keeps seeing the keys.
class KeysBackend {
public:
    virtual ~KeysBackend() = default;
    virtual QString id() const = 0;
    // Starts watching. `power` fires when the power key is pressed, `volume` with +1 / -1 for each
    // volume up / down press (and each auto-repeat).
    virtual void start(std::function<void()> power, std::function<void(int direction)> volume) = 0;
};

// Output volume of the default sink, in percent. Both calls are asynchronous and always call `done`
// from the event loop; `ok` is false when the tool could not be started.
class AudioBackend {
public:
    virtual ~AudioBackend() = default;
    virtual QString id() const = 0;
    // Current volume, 0-100; -1 when the output could not be understood.
    virtual void readVolume(std::function<void(bool ok, int percent)> done) = 0;
    // Changes the volume by `deltaPercent` (negative lowers it), capped at 100%.
    virtual void changeVolume(int deltaPercent, std::function<void(bool ok)> done) = 0;
};
