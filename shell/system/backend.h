#pragma once
#include <functional>
#include <QList>
#include <QString>
#include "cellular.h"
#include "locationparse.h"
#include "status.h"
#include "sysstats.h"
#include "wifi.h"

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

    // The dashboard's detail reads. Only called while the dashboard is open, and each has a default so a
    // backend that does not know them stays valid: "nothing to show".
    virtual QList<CpuCoreTimes> readCoreTimes() { return QList<CpuCoreTimes>(); }  // online cores only
    // Frequency per core id (cpuinfo / cpufreq); the percent is filled in by the front class. Cores that are
    // offline have online == false.
    virtual QList<CpuCoreInfo> readCoreFrequencies() { return QList<CpuCoreInfo>(); }
    virtual QList<ThermalZone> readThermalZones() { return QList<ThermalZone>(); }
    virtual BatteryDetail readBatteryDetail() { return BatteryDetail(); }  // valid == false without a battery
    virtual bool bluetoothPresent() { return false; }  // a Bluetooth controller is registered with the kernel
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
    // Turns the screen: degrees is 0, 90, 180 or 270 (isValidRotation). Asynchronous, fire-and-forget;
    // a failure is logged, never thrown.
    virtual void setRotation(int degrees) = 0;
};

// Device orientation (accelerometer): what the sensor reports, nothing about what the screen should do
// (the mapping lives in orientation.h, the policy in the shell).
struct OrientationState {
    bool available = false;  // the device has an accelerometer
    QString orientation;     // "normal", "left-up", "right-up", "bottom-up"; "" when unknown
};

// Orientation backend. Never throws; the state is pushed through `onState` after start() and after
// every change. The sensor is only powered while it is claimed (setActive(true)), so claim it only
// while someone listens.
class OrientationBackend {
public:
    virtual ~OrientationBackend() = default;
    virtual QString id() const = 0;
    // Starts watching; call once. `onState` is called from the event loop.
    virtual void start(std::function<void(const OrientationState &state)> onState) = 0;
    // Claims (true) or releases (false) the accelerometer.
    virtual void setActive(bool active) = 0;
};

// Ambient light: what the light sensor reports, nothing about what the screen should do (the mapping lives
// in autobrightness.h, the policy in the shell).
struct AmbientLightState {
    bool available = false;  // the device has a light sensor
    double lux = -1.0;       // illuminance in lux; -1 while unknown (not claimed, or nothing read yet)
};

// Ambient light backend. Never throws; the state is pushed through `onState` after start() and after every
// change. The sensor is only powered while it is claimed (setActive(true)), so claim it only while
// someone listens; while released `lux` is -1.
class AmbientLightBackend {
public:
    virtual ~AmbientLightBackend() = default;
    virtual QString id() const = 0;
    // Starts watching; call once. `onState` is called from the event loop.
    virtual void start(std::function<void(const AmbientLightState &state)> onState) = 0;
    // Claims (true) or releases (false) the light sensor.
    virtual void setActive(bool active) = 0;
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
    // Sets the volume to `percent` (clamped to 0-100).
    virtual void setVolume(int percent, std::function<void(bool ok)> done) = 0;
};

// Wi-Fi: everything the front class needs after one look at the device.
struct WifiState {
    bool available = false;  // a Wi-Fi device exists (also while powered off)
    bool powered = false;
    bool scanning = false;
    bool connected = false;  // associated with a network
    QString state;           // the station state, e.g. "connected", "disconnected"; "" without a station
    QString connectedName;   // SSID of the connected network, "" when none
    int bars = 0;            // 0-4, signal of the connected network
    QList<Network> networks; // visible networks, already sorted (sortNetworks)
};

// Wi-Fi backend. Everything is asynchronous and never throws: the state is pushed through `onState`
// (after start() and after every change or refresh()), problems through `onError` ("what: reason").
// Change detection, the list model and the QML API live in the front class (wifiservice.h).
class WifiBackend {
public:
    virtual ~WifiBackend() = default;
    virtual QString id() const = 0;
    // Starts watching the device; call once. The handlers are called from the event loop.
    virtual void start(std::function<void(const WifiState &state)> onState, std::function<void(const QString &error)> onError) = 0;
    // Re-reads the device now (a state follows).
    virtual void refresh() = 0;
    virtual void scan() = 0;
    virtual void setPowered(bool on) = 0;
    // Both take the network's object path (Network::path): SSIDs are not unique. `done` is called once
    // the attempt is over, whether it worked or not.
    virtual void connectTo(const QString &path, const QString &passphrase, std::function<void()> done) = 0;
    virtual void forget(const QString &path) = 0;
};

// Mobile network: the modem, as far as it can be read without a SIM or a data connection.
struct ModemInfo {
    bool available = false;    // a modem object exists
    QString state;             // "failed", "disabled", "enabled", "searching", "registered", "connected" ... ("" when unavailable)
    QString failedReason;      // "sim-missing", "sim-error", ... when state is "failed", else ""
    bool simPresent = false;   // a SIM object is attached to the modem
    QString operatorName;      // registered network operator, "" when unknown
    int signalPercent = -1;    // 0-100, -1 unknown
    QString accessTech;        // "lte", "umts", "gsm", "5gnr" or ""
};

// Modem backend, read-only: the state is pushed through `onInfo` after start() and after every change.
class ModemBackend {
public:
    virtual ~ModemBackend() = default;
    virtual QString id() const = 0;
    virtual void start(std::function<void(const ModemInfo &info)> onInfo) = 0;
    // Re-reads the modem now (an info follows).
    virtual void refresh() = 0;
};

// Bluetooth: one device as BlueZ (or a fake) knows it.
struct BluetoothDevice {
    QString address;          // "AA:BB:CC:DD:EE:FF"
    QString name;             // the alias, else the name, else the address
    QString icon;             // BlueZ Icon hint, e.g. "audio-headset", "input-keyboard"; "" when unknown
    bool paired = false;
    bool connected = false;
    bool trusted = false;
    int rssi = 0;             // dBm; 0 when unknown (not seen by the current discovery)
};

inline bool operator==(const BluetoothDevice &a, const BluetoothDevice &b)
{
    return a.address == b.address && a.name == b.name && a.icon == b.icon && a.paired == b.paired
           && a.connected == b.connected && a.trusted == b.trusted && a.rssi == b.rssi;
}
inline bool operator!=(const BluetoothDevice &a, const BluetoothDevice &b) { return !(a == b); }

// Bluetooth: everything the front class needs after one look at the controller.
struct BluetoothState {
    bool available = false;   // a controller (adapter) exists
    bool powered = false;
    bool discovering = false;
    QList<BluetoothDevice> devices;  // unsorted; the front class sorts them
};

// What a Bluetooth backend reports. All handlers are called from the event loop.
struct BluetoothHandlers {
    std::function<void(const BluetoothState &state)> onState;
    std::function<void(const QString &error)> onError;  // technical text, e.g. "pair: org.bluez.Error.AuthenticationFailed"
    // The pairing agent asks the user to confirm (passkey >= 0: "does it show this number?") or to authorize
    // (passkey -1). The backend holds the answer back until confirmPairing() is called.
    std::function<void(const QString &address, const QString &name, int passkey)> onConfirmationRequested;
    // A confirmation that was asked for is void (BlueZ cancelled it or it timed out).
    std::function<void(const QString &address)> onConfirmationCancelled;
};

// Bluetooth backend. Everything is asynchronous and never throws: the state is pushed through `onState`
// after start() and after every change, problems through `onError`. The discovery timeout, the sort order
// and the QML API live in the front class (bluetoothservice.h).
class BluetoothBackend {
public:
    virtual ~BluetoothBackend() = default;
    virtual QString id() const = 0;
    // Starts watching the controller; call once.
    virtual void start(const BluetoothHandlers &handlers) = 0;
    virtual void setPowered(bool on) = 0;
    virtual void startDiscovery() = 0;
    virtual void stopDiscovery() = 0;
    // The device calls take the device address. pair() also marks the device trusted once it worked.
    virtual void pair(const QString &address) = 0;
    virtual void connectTo(const QString &address) = 0;
    virtual void disconnectFrom(const QString &address) = 0;
    // Removes the device (and its pairing).
    virtual void forget(const QString &address) = 0;
    // The user's answer to a confirmation the backend asked for with onConfirmationRequested.
    virtual void confirmPairing(const QString &address, bool accept) = 0;
};

// Location: what the GNSS receiver of the device reports, as far as the front class needs it.
struct LocationState {
    bool available = false;      // a modem with GPS capability exists
    LocationReading reading;     // the position (fix.valid == false without one) and the satellite counts
};

// Location backend. Everything is asynchronous and never throws: the state is pushed through `onState` after
// start() and after every change, problems through `onError` ("what: reason"). Whether the user wants location
// and what is shown live in the front class (locationservice.h).
class LocationBackend {
public:
    virtual ~LocationBackend() = default;
    virtual QString id() const = 0;
    // Starts watching; call once. The handlers are called from the event loop.
    virtual void start(std::function<void(const LocationState &state)> onState, std::function<void(const QString &error)> onError) = 0;
    // The GNSS engine on (true) or off (false). The wish is kept: when the modem is not there yet it is applied
    // as soon as it appears, and again if the modem comes back. While off the backend reports no fix.
    virtual void setEnabled(bool on) = 0;
};
