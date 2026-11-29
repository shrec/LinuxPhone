#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>

// Per-device choices read from /etc/revive/device.json. The file is optional and so is every key:
// an empty string (or list) means "auto-detect". Pure data, Qt6::Core only.
//
//   {"battery": {"backend": "power_supply", "name": "qcom-battery"}, "stats": {"backend": "proc"},
//    "display": {"backend": "logind", "backlight": "ae94000.dsi.0"}, "power": {"backend": "logind"},
//    "keys": ["gpio-keys", "pm8941_pwrkey"], "audio": {"backend": "wpctl"},
//    "wifi": {"backend": "iwd"}, "modem": {"backend": "modemmanager"}}
struct DeviceProfile {
    QString batteryBackend;  // "" = auto ("power_supply")
    QString batteryName;     // power_supply directory name; "" = the first supply of type Battery
    QString statsBackend;    // "" = auto ("proc")
    QString displayBackend;  // "" = auto ("logind": brightness through logind, screen power through wlopm)
    QString displayBacklight;  // /sys/class/backlight directory name; "" = the first usable device
    QString powerBackend;    // "" = auto ("logind")
    QStringList keysDevices; // evdev device names to watch; empty = auto-detect by key bits
    QString audioBackend;    // "" = auto ("wpctl")
    QString wifiBackend;     // "" = auto ("iwd")
    QString modemBackend;    // "" = auto ("modemmanager")
};

inline bool operator==(const DeviceProfile &a, const DeviceProfile &b)
{
    return a.batteryBackend == b.batteryBackend && a.batteryName == b.batteryName && a.statsBackend == b.statsBackend
           && a.displayBackend == b.displayBackend && a.displayBacklight == b.displayBacklight
           && a.powerBackend == b.powerBackend && a.keysDevices == b.keysDevices && a.audioBackend == b.audioBackend
           && a.wifiBackend == b.wifiBackend && a.modemBackend == b.modemBackend;
}
inline bool operator!=(const DeviceProfile &a, const DeviceProfile &b) { return !(a == b); }

// Parses the JSON text. A missing or non-string key stays empty. Empty input, invalid JSON or a
// non-object returns an empty profile and sets *error; otherwise *error is cleared.
DeviceProfile parseDeviceProfile(const QByteArray &json, QString *error = nullptr);

// $REVIVE_DEVICE_PROFILE if set (for testing), else /etc/revive/device.json.
QString deviceProfilePath();

// Reads and parses `path`. A missing file is normal: an empty profile and no error. An unreadable or
// invalid file gives an empty profile and sets *error.
DeviceProfile loadDeviceProfile(const QString &path, QString *error = nullptr);
