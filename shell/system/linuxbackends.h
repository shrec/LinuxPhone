#pragma once
#include <functional>
#include <memory>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include "backend.h"
#include "backends.h"
#include "deviceprofile.h"

class QProcess;
#include <QTimer>  // EvdevKeysBackend holds its autorepeat timer by value

// The generic Linux backends of Display, Power, Keys and Audio, and their factories. They talk to
// systemd-logind (QtDBus), wlopm, wpctl and /dev/input, so unlike backends.h this part is Linux only
// and lives in its own library (revive_system_linux). The ids are what device.json selects.

// Display: brightness through systemd-logind (Session.SetBrightness, lets the active session write the
// backlight without root), screen power through `wlopm --on/--off *` (DPMS under phoc), rotation through
// `wlr-randr --output <name> --transform <t>`. `output` is the wlr-randr output name; empty = the first
// output `wlr-randr` lists (looked up on the first rotation).
class LogindDisplayBackend : public QObject, public DisplayBackend {
public:
    explicit LogindDisplayBackend(const BacklightDevice &device, const QString &output = QString(), QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("logind"); }
    int maxBrightness() const override { return m_device.max; }
    int readBrightness() override;
    void writeBrightness(int value) override;
    void setScreenPower(bool on) override;
    void setRotation(int degrees) override;

private:
    void applyTransform(const QString &transform);
    void startWlopm();
    void finishWlopm(bool failed, const QString &err);

    BacklightDevice m_device;
    QString m_output;
    bool m_resolving = false;      // a `wlr-randr` listing is running
    QString m_pendingTransform;    // the latest transform asked for while resolving
    QProcess *m_wlopm = nullptr;   // the one wlopm process, reused for every run
    QTimer *m_retryTimer = nullptr; // 150 ms before a refused DPMS change is retried
    bool m_wantedOn = true;        // the latest state asked for
    bool m_wlopmOn = true;         // the state the current/last wlopm run applies
    bool m_wlopmRunning = false;
    int m_attempts = 0;            // failed runs of the current state
};

// Power: Manager.Reboot / PowerOff on the system bus, interactive=false (never ask polkit for a password).
class LogindPowerBackend : public QObject, public PowerBackend {
public:
    explicit LogindPowerBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("logind"); }
    void reboot(std::function<void(const QString &error)> done) override;
    void powerOff(std::function<void(const QString &error)> done) override;

private:
    void call(const QString &method, std::function<void(const QString &error)> done);
};

class QSocketNotifier;

// Keys: /dev/input/event* read through evdev, read-only and non-blocking, never EVIOCGRAB. Watches the
// devices whose name is in `names`; with an empty list (or when none matches) every device that has
// KEY_POWER, KEY_VOLUMEUP or KEY_VOLUMEDOWN.
class EvdevKeysBackend : public QObject, public KeysBackend {
public:
    explicit EvdevKeysBackend(const QStringList &names = QStringList(), const QString &inputRoot = QStringLiteral("/dev/input"),
                              QObject *parent = nullptr);
    ~EvdevKeysBackend() override;
    QString id() const override { return QStringLiteral("evdev"); }
    void start(std::function<void()> power, std::function<void(int direction)> volume) override;

private:
    struct Device {
        int fd;
        QSocketNotifier *notifier;
    };
    int openDevices(const QStringList &names);
    void onDeviceReadable(int fd);
    void closeDevice(int fd);
    void startRepeat(int fd, int code);
    void stopRepeat();
    void onRepeatTimeout();

    QStringList m_names;
    QString m_root;
    QList<Device> m_devices;
    std::function<void()> m_power;
    std::function<void(int)> m_volume;
    QTimer m_repeatTimer;  // software autorepeat of the held volume key
    int m_repeatKey = 0;   // KEY_VOLUMEUP / KEY_VOLUMEDOWN being repeated, 0 when none
    int m_repeatFd = -1;   // the device that reported that key
};

// Audio: the PipeWire default sink through `wpctl`.
class WpctlAudioBackend : public QObject, public AudioBackend {
public:
    explicit WpctlAudioBackend(QObject *parent = nullptr);
    QString id() const override { return QStringLiteral("wpctl"); }
    void readVolume(std::function<void(bool ok, int percent)> done) override;
    void changeVolume(int deltaPercent, std::function<void(bool ok)> done) override;
    void setVolume(int percent, std::function<void(bool ok)> done) override;
};

// Factories. An unknown backend id in the profile logs a warning and falls back to the default.
// profile.displayBackend: "" or "logind"; profile.displayBacklight picks the sysfs device.
std::unique_ptr<DisplayBackend> createDisplayBackend(const DeviceProfile &profile,
                                                     const QString &backlightRoot = QStringLiteral("/sys/class/backlight"));
// profile.powerBackend: "" or "logind".
std::unique_ptr<PowerBackend> createPowerBackend(const DeviceProfile &profile);
// profile.keysDevices: device names to watch; empty = auto-detect.
std::unique_ptr<KeysBackend> createKeysBackend(const DeviceProfile &profile);
// profile.audioBackend: "" or "wpctl".
std::unique_ptr<AudioBackend> createAudioBackend(const DeviceProfile &profile);
// profile.wifiBackend: "" or "iwd" (iwd over the system bus; iwdbackend.cpp).
std::unique_ptr<WifiBackend> createWifiBackend(const DeviceProfile &profile);
// profile.modemBackend: "" or "modemmanager" (ModemManager over the system bus; modembackend.cpp).
std::unique_ptr<ModemBackend> createModemBackend(const DeviceProfile &profile);
// profile.orientationBackend: "" or "iio-sensor-proxy" (net.hadess.SensorProxy over the system bus; sensorproxybackend.cpp).
std::unique_ptr<OrientationBackend> createOrientationBackend(const DeviceProfile &profile);
// profile.ambientLightBackend: "" or "iio-sensor-proxy" (the light sensor of net.hadess.SensorProxy; sensorproxybackend.cpp).
std::unique_ptr<AmbientLightBackend> createAmbientLightBackend(const DeviceProfile &profile);
// $REVIVE_BLUETOOTH_BACKEND: "" or "bluez" (BlueZ over the system bus; bluezbackend.cpp), or "fake" (a canned
// controller for machines without BlueZ). There is no device.json key for it yet.
std::unique_ptr<BluetoothBackend> createBluetoothBackend();
