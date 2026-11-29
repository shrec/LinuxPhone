# Revive.System: one device API

The shell (and any other QML app on revive) gets device state from one interface that looks the same
on every device. What differs per device sits behind it, in a backend picked from the device profile.
Whoever adds something to the shell uses ready properties instead of writing their own file or D-Bus code.

## The rule

**QML and shell code never read sysfs, `/proc` or D-Bus for *device state*, and never run a process to
get it. They use the `Revive.System` singletons.**

```qml
import Revive.System

Text { text: Battery.percent + "%" }                 // battery
Text { text: "cpu " + SystemStats.cpuPercent + "%" } // load
```

(The Wi-Fi status and the other items in the list at the bottom are still in the old per-feature
models; they move behind this layer one by one.)

## Layers

```
QML                    Battery.percent, SystemStats.cpuPercent ...      stable API
  |
front class            BatteryService, SystemStatsService               shell/system/*service.*
  |                    QML_SINGLETON, Q_PROPERTYs, timers, change detection
backend interface      BatteryBackend, SystemStatsBackend               shell/system/backend.h
  |
backend                PowerSupplyBatteryBackend, ProcSystemStatsBackend shell/system/backends.*
  |                    picked by createBatteryBackend(profile) ...
device profile         /etc/revive/device.json (optional)               shell/src/deviceprofile.*
```

- `shell/src` (target `revive_core`, Qt6::Core only) holds the pure logic: file parsers and the profile
  parser. It is unit-tested headless.
- `shell/system` holds `revive_system_core` (backend interfaces, generic Linux backends, factories; Core
  only, also tested headless) and `revive_system`, the QML module `Revive.System`. The module is STATIC
  and linked into `revive-shell` for now; drop `STATIC` in `shell/system/CMakeLists.txt` to ship it as a
  plugin that other QML apps import.
- A front class never reads a file itself: it asks its backend, compares with the last state and emits
  `changed()` only when something differs.

## The device profile

`/etc/revive/device.json` is optional and so is every key; a missing key means auto-detect. A missing or
broken file means everything is auto-detected (a broken file logs a warning).
`$REVIVE_DEVICE_PROFILE` points the shell at another file, for testing.

```json
{
    "battery": { "backend": "power_supply", "name": "qcom-battery" },
    "stats":   { "backend": "proc" }
}
```

| key | meaning | default |
| --- | --- | --- |
| `battery.backend` | battery backend id | `power_supply` |
| `battery.name` | directory under `/sys/class/power_supply` to use; an unknown name falls back to the default | the first supply whose `type` is `Battery` |
| `stats.backend` | CPU/RAM backend id | `proc` |

An unknown backend id logs a warning and falls back to the default backend.

## Capabilities today

| singleton | property | meaning |
| --- | --- | --- |
| `Battery` | `available` | a readable battery exists |
| | `percent` | 0-100, -1 when unknown |
| | `charging` | a charger is connected (status Charging, or on power while Full) |
| | `full` | the battery reports Full |
| | `present` | a battery is inserted |
| | `temperatureC` | degrees Celsius (`temp` is in tenths), NaN when unknown |
| `SystemStats` | `cpuPercent` | busy share of all cores over the last 2 s, -1 until two samples exist |
| | `memUsedPercent` | (MemTotal - MemAvailable) / MemTotal, -1 when unknown |
| | `memUsedMiB`, `memTotalMiB` | the same in MiB, -1 when unknown |

Battery polls every 10 s, and at once when the charger's `online` flag changes (that flag is polled every
2 s, which is cheap). SystemStats samples every 2 s.

## Adding a capability

Say `Backlight`. Four pieces, in this order:

1. **Pure logic in `shell/src`** (only if there is parsing): `backlightread.h/.cpp`, Qt6::Core only, no
   file or D-Bus access beyond what a test can fake with a temp directory. Add the files to `revive_core`
   in `shell/CMakeLists.txt`.
2. **Backend interface and a generic Linux backend** in `shell/system`: an abstract class in `backend.h`
   (`id()` plus the reads/writes it needs), an implementation and a `createBacklightBackend(profile)`
   factory in `backends.h/.cpp`. The factory reads its key from `DeviceProfile` (add the field in
   `shell/src/deviceprofile.h` and read it in `parseDeviceProfile`). Unknown id: warn and fall back.
3. **Front class** `shell/system/backlightservice.h/.cpp`: `QML_NAMED_ELEMENT(Backlight)`,
   `QML_SINGLETON`, `Q_PROPERTY`s with a `changed()` signal, `Q_INVOKABLE` setters, a `QTimer` if it
   needs polling. Add the files to `SOURCES` of `qt_add_qml_module(revive_system ...)` in
   `shell/system/CMakeLists.txt`. Keep property names the same on every device.
4. **Profile key and tests**: document the key in the table above; test the parser in `tst_*` against
   malformed input, and the backend selection in `tst_deviceprofile.cpp` with a temp directory
   standing in for sysfs.

Test rules: no `R"(...)"` raw string literals in Qt Test files (moc skips such a file and the link fails
on the missing vtable); keep `revive_core` and `revive_system_core` on Qt6::Core so `ctest` runs
without a display. The QML module itself (`revive_system`) is only built with the shell on Linux.

## Adding a device

1. **Only a profile entry**, when the generic backend works but the hardware has its own names: put
   `devices/<device>/rootfs/etc/revive/device.json` in the device tree. The Xiaomi Mi A2 ships
   `{"battery": {"backend": "power_supply", "name": "qcom-battery"}}`. Without the file the first
   `Battery` supply is used, which is also right on most phones.
2. **A new backend**, when the device exposes the state differently (a vendor daemon, an ioctl, D-Bus):
   implement the interface from `shell/system/backend.h`, add it to the matching `create...Backend`
   factory under a new id, and select it in the device's `device.json`. No QML changes: the front class
   and the properties stay the same.

## Still to move behind Revive.System

| capability | today |
| --- | --- |
| backlight | `BacklightModel` (`shell/src/backlight*`) |
| power / reboot | `PowerModel` |
| hardware keys, screen power | `hwkeys.*` |
| volume | `volume.*` |
| Wi-Fi | `StatusModel` / `WifiModel` (iwd over D-Bus) |
| modem | not implemented yet |
| sensors | not implemented yet |
