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
Slider { onMoved: Display.setPercent(value) }        // brightness (Display, Power, HardwareKeys, Audio, Wifi, Modem, Bluetooth: see below)
```

(The items in the list at the bottom are not behind this layer yet; they move one by one.)

## Layers

```
QML                    Battery.percent, Display.percent, Wifi.bars, Modem.state ...  stable API
  |
front class            BatteryService, SystemStatsService, DisplayService,  shell/system/*service.*
  |                    PowerService, KeysService, AudioService,
  |                    WifiService, ModemService, OrientationService,
  |                    AmbientLightService, SensorsService, BluetoothService, LocationService,
  |                    NotificationsService (a D-Bus server, no backend; its model is NotificationModel in shell/src)
  |                    QML_SINGLETON, Q_PROPERTYs, timers, throttling, change detection
backend interface      BatteryBackend, SystemStatsBackend, DisplayBackend,  shell/system/backend.h
  |                    PowerBackend, KeysBackend, AudioBackend,
  |                    WifiBackend, ModemBackend, OrientationBackend,
  |                    AmbientLightBackend, BluetoothBackend, LocationBackend
backend                PowerSupplyBatteryBackend, ProcSystemStatsBackend    shell/system/backends.*
  |                    LogindDisplayBackend, LogindPowerBackend,            shell/system/linuxbackends.*
  |                    EvdevKeysBackend, WpctlAudioBackend,
  |                    IwdWifiBackend                                       shell/system/iwdbackend.*
  |                    ModemManagerBackend                                  shell/system/modembackend.*
  |                    BluezBluetoothBackend, FakeBluetoothBackend           shell/system/bluezbackend.*, fakebluetoothbackend.h
  |                    ModemLocationBackend, FakeLocationBackend             shell/system/modemlocationbackend.*, fakelocationbackend.h
  |                    (NMEA / gps-raw parsing: pure, locationparse.*)       shell/system/locationparse.*
  |                    SensorProxyBackend, SensorProxyLightBackend          shell/system/sensorproxybackend.*
  |                    IioDeviceReader (used by SensorsService)             shell/system/iioreader.*
  |                    picked by createBatteryBackend(profile) ...
device profile         /etc/revive/device.json (optional)                   shell/src/deviceprofile.*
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
    "stats":   { "backend": "proc" },
    "display": { "backend": "logind", "backlight": "ae94000.dsi.0", "output": "DSI-1" },
    "power":   { "backend": "logind" },
    "keys":    ["gpio-keys", "pm8941_pwrkey"],
    "audio":   { "backend": "wpctl" },
    "wifi":    { "backend": "iwd" },
    "modem":   { "backend": "modemmanager" },
    "orientation": { "backend": "iio-sensor-proxy", "bottom_up": false },
    "ambientLight": { "backend": "iio-sensor-proxy" }
}
```

| key | meaning | default |
| --- | --- | --- |
| `battery.backend` | battery backend id | `power_supply` |
| `battery.name` | directory under `/sys/class/power_supply` to use; an unknown name falls back to the default | the first supply whose `type` is `Battery` |
| `stats.backend` | CPU/RAM backend id | `proc` |
| `display.backend` | display backend id: brightness through systemd-logind, screen power through `wlopm` | `logind` |
| `display.backlight` | directory under `/sys/class/backlight` to use; an unknown or unusable name falls back to the default | the first device (in name order) with a `max_brightness` above 0 |
| `power.backend` | power backend id (systemd-logind `Reboot` / `PowerOff`, never a polkit prompt) | `logind` |
| `keys` | list of evdev device names (as in `/proc/bus/input/devices`) to watch; when none of them exists the shell warns and auto-detects | every `/dev/input/event*` that has KEY_POWER, KEY_VOLUMEUP or KEY_VOLUMEDOWN |
| `audio.backend` | audio backend id (the PipeWire default sink through `wpctl`) | `wpctl` |
| `wifi.backend` | Wi-Fi backend id (iwd over the system D-Bus) | `iwd` |
| `modem.backend` | modem backend id (ModemManager over the system D-Bus, read-only) | `modemmanager` |
| `display.output` | `wlr-randr` output name that rotation turns (e.g. `DSI-1`) | the first output `wlr-randr` lists |
| `orientation.backend` | orientation backend id (iio-sensor-proxy over the system D-Bus) | `iio-sensor-proxy` |
| `orientation.bottom_up` | JSON boolean; `true` turns the screen 180 degrees for `bottom-up`, `false` ignores it | `false` |
| `ambientLight.backend` | ambient light backend id (the light sensor of iio-sensor-proxy over the system D-Bus) | `iio-sensor-proxy` |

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
| | `active`, `memAvailableMiB`, `swapTotalMiB`, `swapUsedMiB`, `coreCount`, `cores`, `thermalZones`, `batteryDetailAvailable`, `batteryStatus`, `batteryVoltageV`, `batteryCurrentMA`, `bluetoothPresent` | the dashboard's detail, read only while `active`: see "The system dashboard" below |
| `Display` | `available` | the device has a backlight |
| | `percent` | brightness 0-100 (`percentChanged`) |
| | `screenOn` | the screen is powered, as last set (`screenOnChanged`) |
| | `setPercent(int)` | sets the brightness; clamped to a 5% floor, shown at once, written at most every 50 ms (the last value always goes out) |
| | `commit()` | sends a still pending brightness now (call on release) |
| | `refresh()` | re-reads the device (call when the shade opens); ignored while a write is pending |
| | `toggleScreen()`, `setScreenOn(bool)` | screen on / off (DPMS); `setScreenOn` does nothing when already in that state |
| | `rotation` | 0, 90, 180 or 270, as last set (`rotationChanged`) |
| | `setRotation(int)` | turns the screen with `wlr-randr --output <name> --transform ...`; anything but 0/90/180/270 is ignored; always sent to the compositor |
| `Power` | `reboot()`, `powerOff()` | restart / power off, asynchronous |
| | `lastError` | text of the last failed request, `""` otherwise (`lastErrorChanged`) |
| | `clearError()` | clears `lastError` |
| `HardwareKeys` | `powerPressed()` | signal: the power key went down |
| | `volumeStep(int direction)` | signal: +1 volume up, -1 volume down; repeats while the key is held |
| `Audio` | `volume` | output volume 0-100 (`volumeChanged`) |
| | `stepVolume(int direction)` | one step (5%, capped at 100%) up for `direction > 0`, down for `< 0` |
| | `setVolume(int percent)` | sets the system volume (`wpctl set-volume @DEFAULT_AUDIO_SINK@ <p>%`), clamped to 0-100. One backend job runs at a time and the latest requested level wins, so a slider drag does not flood `wpctl`. `volume` follows the re-read, not the call. An absolute set replaces steps still pending; steps made after it apply on top of it. Never emits `volumeUpdated` (no on-screen bar for a drag) |
| | `refresh()` | re-reads the level, for when it changed elsewhere (another app, `wpctl`). Goes through the one-job queue: with a job running or changes pending the read waits and runs after them. Repeated calls merge into one read. `volume` follows the read; never emits `volumeUpdated` (no on-screen bar). The shell calls it when quick settings opens and when the volume bar appears |
| | `volumeUpdated()` | signal: a step's new level was read back (not emitted for the initial read, nor after `setVolume` or `refresh`) |
| | initial read | when the first read fails or finds no level (e.g. PipeWire not up yet) it is retried every 2 s, at most 10 times, until a level arrives |
| `Wifi` | `available` | a Wi-Fi device exists (also while it is switched off) |
| | `powered`, `scanning` | the radio is on / a scan runs |
| | `connected` | associated with a network (what the status bar icon shows) |
| | `connectedName` | SSID of the connected network, `""` when none |
| | `bars` | 0-4 bars for the connected network (`signalBars` on its dBm) |
| | `state` | the station state as the backend reports it (`connected`, `disconnected`, ...) |
| | `connectingName` | SSID while a `connectTo` runs, `""` otherwise |
| | `lastError` | text of the last failed request (`"what: reason"`), `""` otherwise |
| | `active` | writable: set it while the quick settings shade or Settings is open; becoming true reads the device again |
| | networks model | `Wifi` is also the list model of the visible networks (sorted: connected first, then strongest). Roles `name`, `path`, `bars` (0-4), `strength` (dBm), `secured`, `known` (a saved profile exists), `connected` |
| | `scan()`, `setPowered(bool)` | scan for networks / switch the radio |
| | `connectTo(path, passphrase)` | connects to the network with that object path (`path` role, SSIDs are not unique); an empty passphrase for open or saved networks; one connect at a time |
| | `forget(path)` | deletes the saved profile of a known network |
| | `refresh()` | reads the device now |
| `Modem` | `available` | a modem object exists (ModemManager is running and sees a modem) |
| | `state` | `failed`, `disabled`, `enabled`, `searching`, `registered`, `connected` and the other ModemManager states (`initializing`, `locked`, `disabling`, `enabling`, `disconnecting`, `connecting`, `unknown`); `""` while unavailable |
| | `failedReason` | why the state is `failed`: `sim-missing`, `sim-error`, `unknown`; `""` otherwise |
| | `simPresent` | a SIM object is attached to the modem |
| | `operatorName` | operator of the network while registered, `""` otherwise |
| | `signalPercent` | signal quality 0-100 while registered, -1 unknown |
| | `accessTech` | `lte`, `umts`, `gsm`, `5gnr` while registered, else `""` |
| | `bars` | 0-4 from `signalPercent` (`signalPercentToBars`: 1-25 one bar, 26-50 two, 51-75 three, 76-100 four) |
| | `registered` | attached to a network (`registered`, `connected`, `connecting`, `disconnecting`) |
| | `accessTechLabel` | `4G` for `lte`, `3G` for `umts`, `2G` for `gsm`, `5G` for `5gnr`, else `""` |
| `Bluetooth` | `available` | a Bluetooth controller exists (BlueZ is running and has an adapter), also while it is off |
| | `powered`, `discovering` | the adapter is on / a scan runs |
| | `connectedName` | alias of the first connected device, `""` when none |
| | `lastError` | text of the last failed request (`"what: org.bluez.Error.Name"`), `""` otherwise |
| | devices model | `Bluetooth` is also the list model of the known and found devices (paired first, then by name). Roles `address`, `name`, `icon`, `paired`, `connected`, `trusted`, `rssi` (0 when unknown) |
| | `setPowered(bool)`, `startDiscovery()`, `stopDiscovery()` | switch the adapter / scan for devices (stops itself after 30 s) / stop the scan |
| | `pair(address)`, `connectTo(address)`, `disconnectFrom(address)`, `forget(address)` | pair / connect / disconnect / remove a device |
| | `confirmPairing(address, accept)` | answers the pairing agent's question |
| | `confirmationRequested(address, name, passkey)`, `confirmationCancelled(address)` | signals of the pairing agent (passkey -1: only permission is asked): see "Bluetooth" below |
| `Location` | `available` | a modem with GPS capability exists (ModemManager is running and the modem has `gps-raw` / `gps-nmea`) |
| | `enabled` | the user's switch; **off by default**, kept in QSettings (`locationEnabled`) |
| | `hasFix` | the coordinates are current |
| | `latitude`, `longitude`, `altitude` | degrees / metres, `NaN` without a fix (altitude: also when unknown) |
| | `accuracy` | horizontal error in metres, `-1` when unknown |
| | `satellitesInUse`, `satellitesInView` | from NMEA, `-1` when unknown |
| | `lastFixTime` | UTC time of the last fix (invalid date before the first one) |
| | `lastError` | text of the last failed request, `""` otherwise |
| | `setEnabled(bool)` | switch the GNSS receiver on / off (`gps-nmea` + `gps-raw` in ModemManager): see "Location" below |
| `Orientation` | `available` | the device has an accelerometer |
| | `orientation` | `normal`, `left-up`, `right-up`, `bottom-up`, `""` when unknown |
| | `rotation` | screen rotation for it: 0, 90, 270 (180 for `bottom-up` only with `orientation.bottom_up`), -1 = keep the current one |
| | `active` | writable: claims the accelerometer while true and releases it when false (the sensor sleeps unclaimed) |
| | `locked` | writable, default `true`, kept in QSettings: the user's rotation lock (the singleton only stores it; `Main.qml` applies it) |
| `AmbientLight` | `available` | the device has a light sensor |
| | `lux` | illuminance in lux, -1 when unknown (no sensor, or not claimed) |
| | `active` | writable: claims the light sensor while true and releases it when false (the sensor sleeps unclaimed) |
| | `autoBrightness` | writable, kept in QSettings (`autoBrightness`): the user's automatic brightness choice; default `true` when `available`, else `false` (the singleton only stores it; `Main.qml` applies it) |
| | `brightnessForLux(lux)` | backlight percent 1-100 for a lux value (`brightnessForLux` of `shell/src/autobrightness.h`) |
| | `shouldChangeBrightness(current, target)` | true when the two percents differ by more than 5 points (smoothing threshold) |
| `Sensors` | list model of the IIO devices | roles `name`, `kind`, `deviceState`, `source`, `channels`; `active`, `count`, `workingCount`, `refresh()`: see "Sensors (IIO) and the system dashboard" below |
| `Notifications` | `model`, `count`, `serving` | the notification list (roles `notifId`, `appName`, `summary`, `body`, `icon`, `actions`, `urgency`, `expireTimeout`, `hasDefault`) and whether the shell owns `org.freedesktop.Notifications` |
| | `invokeDefault(id)`, `dismiss(id)`, `clearAll()`, `entry(id)`, `bannerTimeoutMs(ms)` | tap / dismiss / clear all / one entry / banner time: see "Notifications" below |
| | `posted(id)`, `closed(id, reason)` | signals: a notification arrived or was replaced / an entry was removed |

Battery polls every 10 s, and at once when the charger's `online` flag changes (that flag is polled every
2 s, which is cheap). SystemStats samples every 2 s, every second and with the per-core detail while the
dashboard is open (`SystemStats.active`).

`Wifi` follows iwd's D-Bus signals (debounced by 150 ms) and also reads every 10 s, because the signal
strength of the connected network does not come with a signal; the same poll feeds the status bar icon, so
there is one iwd reader. Every D-Bus call is asynchronous. The iwd agent (which answers iwd's request for a
passphrase while `connectTo` runs) belongs to the backend.

`Modem` is read-only: it never enables, connects or dials. The `modemmanager` backend follows
`InterfacesAdded` / `InterfacesRemoved` / `PropertiesChanged` on `org.freedesktop.ModemManager1` (debounced)
and re-reads with one asynchronous `GetManagedObjects`; a 30 s timer only catches a missed signal.
Measured on the Mi A2 (2026-11-29) with no SIM detected yet: `available` true, `state` `failed`,
`failedReason` `sim-missing`, `simPresent` false. The status bar then shows the dimmed, slashed cellular
icon, and quick settings say "no SIM" ("SIM არ არის" in Georgian).

### Bluetooth

`Bluetooth` scans for devices, pairs, connects and forgets them. It is built like `Wifi`: the front class
`BluetoothService` (`shell/system/bluetoothservice.*`) holds the properties and the list model, the backend
(`BluetoothBackend` in `shell/system/backend.h`) is the transport. There is no UI in this layer; Settings >
Bluetooth builds on it (see "The Settings window" below). Measured on the Mi A2: controller `hci0` (WCN3990), BlueZ 5.88, `bluetooth.service` active.

```qml
ListView { model: Bluetooth; delegate: Text { required property string name; text: name } }
Button { onClicked: Bluetooth.startDiscovery() }
Connections { target: Bluetooth
    function onConfirmationRequested(address, name, passkey) { dialog.ask(address, name, passkey) }
    function onConfirmationCancelled(address) { dialog.close() }
}
```

| member | meaning |
| --- | --- |
| `available` | a controller (BlueZ adapter) exists, also while it is switched off; `false` without BlueZ or without an adapter |
| `powered`, `discovering` | the adapter is on / a scan runs |
| `connectedName` | alias of the first connected device (in list order), `""` when none |
| `lastError` | text of the last failed request, `""` otherwise. Technical, with the BlueZ error name: `"pair: org.bluez.Error.AuthenticationFailed"`. Not translated. Every request clears it first |
| devices model | `Bluetooth` is also the list model of the known and found devices. Roles `address` (`AA:BB:CC:DD:EE:FF`), `name` (alias, else name, else address), `icon` (BlueZ `Icon` hint such as `audio-headset`, `input-keyboard`, `phone`; `""` when unknown), `paired`, `connected`, `trusted`, `rssi` (dBm, 0 when unknown). Sorted: paired devices first, then the found ones, each group by name (case-insensitive, the address breaks ties) |
| `setPowered(bool)` | switches the adapter on / off (off also ends a scan) |
| `startDiscovery()` | scans; **stops itself after 30 s**, and calling it again restarts that time. Without a controller it only sets `lastError`. BlueZ refuses it while the adapter is off (`org.bluez.Error.NotReady` in `lastError`) |
| `stopDiscovery()` | stops the scan now and cancels the 30 s stop |
| `pair(address)` | starts pairing (`Device1.Pair`); the agent asks the user through `confirmationRequested`. A successful pairing sets `Trusted` |
| `connectTo(address)`, `disconnectFrom(address)` | `Device1.Connect` / `Disconnect` |
| `forget(address)` | `Adapter1.RemoveDevice`: the device and its pairing are gone |
| `confirmPairing(address, accept)` | the user's answer to the pending request of that device |
| `confirmationRequested(address, name, passkey)` | signal: the agent needs an answer. `passkey` is the number both screens show (0-999999, show it with six digits), `-1` when only permission is asked (`RequestAuthorization`) |
| `confirmationCancelled(address)` | signal: that request is void (BlueZ cancelled it, or the 30 s ran out): close the dialog |

Changes of the list: a new or vanished device, or a different sorted order, resets the model; otherwise only
the row values change (`dataChanged`), so a signal strength that moves does not make the list jump.

BlueZ backend (`bluez`, `shell/system/bluezbackend.*`, QtDBus on the system bus, part of
`revive_system_linux`):

- **Asynchronous.** Every call is a `QDBusPendingCallWatcher`; there is no `QDBusInterface` (its constructor
  introspects synchronously) and nothing waits for a reply, so no D-Bus call blocks the UI thread. Errors go to
  `lastError`.
- **Reading.** One `GetManagedObjects` on `org.bluez` gives the first adapter (by object path, `hci0` on the
  Mi A2) and the devices below it. After that `InterfacesAdded` / `InterfacesRemoved` and `PropertiesChanged`
  update the cache and the list live. A 60 s re-read only catches a missed signal.
- **No BlueZ, no adapter.** `available` is `false`, the list is empty and nothing is reported as an error. A
  `QDBusServiceWatcher` on `org.bluez` clears the state when `bluetoothd` goes away; when it comes back, or an
  adapter appears later (`InterfacesAdded` with `Adapter1`), everything is read again and the agent is
  registered again.
- **Requests.** `setPowered` sets `Adapter1.Powered`; `startDiscovery` / `stopDiscovery` call
  `StartDiscovery` / `StopDiscovery` (a failed stop is not reported: the scan usually ended already);
  `pair`, `connectTo`, `disconnectFrom` call `Pair` (timeout 120 s, it includes the user's answer), `Connect`
  (30 s), `Disconnect` on the device's object path, found by its address.
- **Fake.** `FakeBluetoothBackend` (`shell/system/fakebluetoothbackend.h`, header-only, in
  `revive_system_core`) has no controller and needs no D-Bus: it applies every request at once and has hooks
  to add, change and remove devices and to simulate the agent. `tst_bluetooth` uses it. On a machine without
  BlueZ, `REVIVE_BLUETOOTH_BACKEND=fake` makes the shell use it with two sample devices; `bluez` (the default)
  or an empty value gives BlueZ, an unknown value warns and falls back. There is no `device.json` key for the
  Bluetooth backend yet (`DeviceProfile` does not have one).

The pairing agent (`BluezAgent`, `org.bluez.Agent1` exported at `/revive/bluez_agent`):

| BlueZ call | behaviour |
| --- | --- |
| registration | `AgentManager1.RegisterAgent(path, "DisplayYesNo")`, then `RequestDefaultAgent`. The capability must be `DisplayYesNo`: with `NoInputNoOutput` BlueZ would use Just Works and never ask, so the confirmation could not happen |
| `RequestConfirmation(device, passkey)` | emits `confirmationRequested(address, name, passkey)`; the D-Bus reply is **delayed** (`setDelayedReply`) until `confirmPairing(address, accept)`: accept gives an empty reply, reject gives `org.bluez.Error.Rejected` |
| `RequestAuthorization(device)` | the same with passkey `-1` |
| `Cancel()` | replies `org.bluez.Error.Canceled` to every waiting request and emits `confirmationCancelled(address)` |
| 30 s timeout | no answer within 30 s: `org.bluez.Error.Rejected` and `confirmationCancelled(address)` |
| `RequestPinCode`, `RequestPasskey`, `DisplayPinCode`, `DisplayPasskey` | `org.bluez.Error.Rejected`: there is no PIN or passkey UI |
| `AuthorizeService(device, uuid)` | allowed (empty reply) only for a device that is paired **and** trusted, `org.bluez.Error.Rejected` otherwise; it answers from the cached device list and never calls BlueZ |
| `Release()` | drops the waiting requests (`confirmationCancelled` for each) |

A second request for the same device replaces the first (which gets `Rejected`). After a successful `pair`, and
after a pairing the user accepted that the other device started, the backend sets `Trusted` to `true`, so the
device can connect again and use its services without asking.

Tests: `tst_bluetooth` (Linux only, because it compiles `bluetoothservice.cpp` next to `revive_system_linux`)
covers power, the discovery timeout (a short injected one, `setDiscoveryTimeoutMs`), list updates and order,
pair / connect / disconnect / forget, a confirmation that is accepted or rejected and reaches the backend, and a
cancel. It needs neither BlueZ nor a D-Bus connection.

### Location

`Location` is the position of the phone from the GNSS receiver in the modem. It is built like `Bluetooth`: the
front class `LocationService` (`shell/system/locationservice.*`) holds the properties, the backend
(`LocationBackend` in `shell/system/backend.h`) is the transport. Settings > Location builds on it (see "The
Settings window" below). Measured on the Mi A2 (2026-12-02): `mmcli -m any --location-status` lists
`3gpp-lac-ci`, `gps-raw`, `gps-nmea`, `agps-msa`, `agps-msb` and assistance `xtra`; after enabling `gps-nmea` and
`gps-raw` the sentences arrive (`$GPGSA,A,1,...`, `$GPGGA,,,,,,0,...` while there is no fix indoors).

```qml
Switch { checked: Location.enabled; onToggled: Location.setEnabled(checked) }
Text { text: Location.hasFix ? Location.latitude.toFixed(5) + ", " + Location.longitude.toFixed(5) : "searching..." }
```

| member | meaning |
| --- | --- |
| `available` | a modem with GPS capability (`gps-raw` or `gps-nmea` in the Location interface's `Capabilities`) exists; `false` without ModemManager, without a modem or without GPS |
| `enabled` | the user's switch. **Off by default** and remembered across restarts in `QSettings` (`revive/shell`, `locationEnabled`). It is the wish, not what the modem reports: it stays `true` while the modem is away and is applied when it comes back |
| `hasFix` | the position below is current. `false` while searching, while off and while unavailable |
| `latitude`, `longitude` | degrees (south and west negative); `NaN` without a fix |
| `altitude` | metres above sea level; `NaN` when unknown (NMEA GGA or gps-raw give it) |
| `accuracy` | estimated horizontal error in metres, `-1` when unknown. From NMEA the receiver gives no error figure, so it is estimated as HDOP x 5 m (`kNmeaMetresPerHdop`) |
| `satellitesInUse`, `satellitesInView` | from NMEA: GGA's count (else the satellites named by GSA) and GSV's totals summed over the constellations; `-1` when no sentence says (also while searching without any, and while off) |
| `lastFixTime` | UTC time of the latest fix (the receiver's own time, else the moment it was first seen); an invalid date before the first fix. It stays while the fix is lost and is cleared when location is turned off |
| `lastError` | text of the last failed request (`"setup: <message> (<error name>)"`), `""` otherwise. Technical, not translated. Every `setEnabled` clears it first |
| `setEnabled(bool)` | turns location on or off and remembers it. On enables `gps-nmea` and `gps-raw` in ModemManager, off disables them again. Off also drops the position, the satellite counts and the time at once. Asking for the state it already has does nothing |
| `changed()`, `lastErrorChanged()` | signals; `changed()` covers everything but `lastError`, and is only emitted when a value differs |

Privacy: the GNSS engine only runs while the user has location on. A shell that never had it turned on never
touches the receiver (not even to switch it off at startup: another client such as geoclue may be using it),
and while the switch is off the service keeps and shows no coordinates, whatever the modem does.

ModemManager backend (`modemmanager`, `shell/system/modemlocationbackend.*`, QtDBus on the system bus, part of
`revive_system_linux`):

- **Asynchronous.** Every call is a `QDBusPendingCallWatcher`; no `QDBusInterface`, nothing waits for a reply.
- **Reading.** One `GetManagedObjects` on `org.freedesktop.ModemManager1` finds the first modem with an
  `org.freedesktop.ModemManager1.Modem.Location` interface (`Capabilities`, `Enabled`, `SignalsLocation`,
  `Location`). After that `PropertiesChanged` of that interface updates the cache live (ModemManager emits it about
  once a second while it signals locations); `InterfacesAdded` / `InterfacesRemoved` and ModemManager (re)starting
  read everything again (debounced 250 ms); a 30 s timer only catches a missed signal.
- **Switching.** `setEnabled(true)` calls `Location.Setup(enabled | gps-raw | gps-nmea, signal_location = true)`
  on the modem; `setEnabled(false)` calls it without the two GPS bits. Other sources (`3gpp-lac-ci`...) keep
  their state. The wish is held by the backend: while the modem is not there it is applied the moment it appears
  (and again when it comes back); the shell hands the remembered wish over when `Location` is created.
- **Authorization.** `Setup` needs polkit's approval; the shell runs as the phone user in the active session, which
  polkit allows (as for Wi-Fi). A refusal (or any other D-Bus error) is reported once in `lastError` and not retried
  until the next `setEnabled` or until the modem comes back; it never blocks.
- **Data.** The `Location` property is `a{uv}`: source bit 2 (`gps-raw`) is `a{sv}` with `latitude`, `longitude`,
  `altitude`, `utc-time`; bit 4 (`gps-nmea`) is the NMEA sentences as one string. Both are parsed by the pure
  functions of `shell/system/locationparse.*`; the raw fix wins, NMEA fills in altitude, accuracy and the satellites.

The parsing (`locationparse.h`, Qt6::Core only, in `revive_system_core`): `parseNmea(text)` reads GGA (fix when
quality > 0, altitude, satellites in use, HDOP), RMC (fix when status is `A`, the date), GSA (satellites named,
HDOP) and GSV (satellites in view, per constellation: the count repeats in every message of a talker, so it is
taken once per talker and summed); a sentence whose `*HH` checksum is wrong, that is cut off or not NMEA is
ignored; `parseGpsRaw(map)` needs a latitude and a longitude; `parseGpsTime` reads ISO 8601 (also the basic
`20261212T100000Z` form) and NMEA `hhmmss.ss`; `mergeLocation(raw, nmea)` combines the two. Coordinates are
validated (`4807.038,N` is 48.1173 degrees; 61 minutes, a latitude above 90 or a wrong hemisphere are rejected).

**Fake.** `FakeLocationBackend` (`shell/system/fakelocationbackend.h`, header-only, in `revive_system_core`) has
no receiver and needs no D-Bus: it applies every request at once, reports nothing while the engine is off, keeps the
wish across the modem going away (`setAvailable(false)` / `true`) and has hooks to simulate a reading
(`simulateReading`) and a refused request (`failNextWith`). `tst_location` uses it. On a machine without
ModemManager, `REVIVE_LOCATION_BACKEND=fake` makes the shell use it with a canned open-sky reading once the
switch is on; `modemmanager` (the default) or an empty value gives ModemManager, an unknown value warns and falls
back. There is no `device.json` key for the Location backend yet (`DeviceProfile` does not have one).

Tests: `tst_location` (Linux only, because it compiles `locationservice.cpp` next to `revive_system_linux`)
covers the parsing (checksums, coordinates, fix, no fix, satellites from GSA and GSV, bad sentences, gps-raw,
time formats, merging) and the service against the fake backend (off by default and the receiver untouched, on
and off reaching the backend, a fix appearing / moving / lost, searching with satellites only, no modem, a refused
request in `lastError`, the switch remembered across restarts). It points `QSettings` at a temporary directory
and needs neither ModemManager nor a D-Bus connection.

### The Settings window

`shell/qml/Settings.qml` is a full-screen window like the dashboard (`Main.qml` owns it: layer-shell top layer,
mapped above the launcher and the apps, the status bar and the home strip stay visible; it takes the keyboard on
demand so a passphrase or PIN can be typed). It opens from the gear in the quick settings shade, or from the label
part of the Wi-Fi / Bluetooth tile (that opens the page). A list of sections, each with its page in
`shell/qml/settings/`; the back control goes from a page to the list and, from the list, closes Settings; the home
gesture closes it from anywhere. Settings never opens while the phone is locked (the gear is hidden, `openSettings`
refuses) and locking closes it. It reads only `Revive.System`:

| section | page | uses |
| --- | --- | --- |
| Wi-Fi | `WifiPage.qml` | `Wifi`: switch, scan, the network list, passphrase entry, forget (`Wifi.active` is set while Settings or the shade is open) |
| Bluetooth | `BluetoothPage.qml` | `Bluetooth`: switch, scan, paired devices (connect, disconnect, forget), found devices (pair). The pairing question (`confirmationRequested` -> yes / no -> `confirmPairing`; `confirmationCancelled` removes it) is asked by `Settings.qml` over every page, and a pending one is refused when Settings closes or the phone locks |
| Location | `LocationPage.qml` | `Location`: the switch (off by default), "searching for satellites..." or the coordinates with the accuracy and the time of the last fix, the satellites in use / in view, `lastError`. `Settings.qml` reads `Location.enabled` when it is created, so a switch left on is applied to the modem soon after the shell starts |
| Display | `DisplayPage.qml` | `Display` brightness with `AmbientLight.autoBrightness`, `Orientation.locked`, `ThemeModel` |
| Sound | `SoundPage.qml` | `Audio.volume`, `Audio.setVolume` |
| Lock screen | `LockPage.qml` | `LockPin` (set, change, remove with the same lockout handling as before) |
| Language | `LanguagePage.qml` | `LanguageModel` |
| System | `SystemPage.qml` | opens the dashboard. The device API has no device name, kernel or revive version yet, so none is shown |

The quick settings shade keeps notifications, the Wi-Fi and Bluetooth tiles, the brightness and volume sliders,
the rotation chip and the power buttons.

### Orientation and screen rotation

`Orientation` reports how the phone is held; `Display.rotation` / `Display.setRotation(degrees)` turn the
screen. Neither decides anything: the policy ("follow the sensor unless locked") is in `Main.qml`.

- **Sensor.** The `iio-sensor-proxy` backend (`shell/system/sensorproxybackend.*`) talks to
  `net.hadess.SensorProxy` on the system bus with asynchronous QtDBus: `GetAll` for `HasAccelerometer` and
  `AccelerometerOrientation`, and `PropertiesChanged` after that. On the Mi A2 the accelerometer is a BOSCH
  BMI120 behind `qcom-smgr-accel` (a buffer-only IIO device) and the proxy reports `normal`, `left-up`,
  `right-up`, `bottom-up`.
- **Claiming.** The sensor only measures while somebody holds a claim, so the backend calls
  `ClaimAccelerometer` when `Orientation.active` becomes true and `ReleaseAccelerometer` when it becomes
  false, and claims again if the proxy restarts. `Main.qml` binds `active` to `!Orientation.locked`: with
  the (default) lock on, the accelerometer is never claimed. A claim needs an active local session (or
  root); the shell runs in the seat's session.
- **Mapping.** `rotationForOrientation(name, allowBottomUp)` in `shell/src/orientation.*` is pure and
  unit-tested (`tst_orientation`): `normal` 0, `left-up` 90, `right-up` 270, `bottom-up` 180 when
  `orientation.bottom_up` is true, else -1 (ignored, so the screen does not flip when the phone is picked
  up); `""`, `undefined` and unknown names are -1. `Orientation.rotation` is that value; -1 means "keep
  the current rotation".
- **Turning the screen.** `Display.setRotation(degrees)` accepts 0, 90, 180, 270 and runs
  `wlr-randr --output <name> --transform <normal|90|180|270>` (`QProcess` with an argument list, no
  shell). `<name>` is `display.output` from the profile, else the first output `wlr-randr` lists (looked
  up once; DSI-1 on the Mi A2). The call is always sent, even when `rotation` already has that value;
  `rotationChanged` only fires on a change. `wlr-randr` is part of the rootfs (`build.sh`).
- **Policy and lock.** `Main.qml` waits 500 ms after `Orientation.rotation` changes before it calls
  `Display.setRotation`. `Orientation.locked` (default `true`) is the user's choice, kept in `QSettings`
  (`revive/shell`, `rotationLocked`); locked means portrait, and the quick settings "rotate locked / auto"
  chip toggles it. The shell windows are anchored to the output edges, so they follow the new size; the
  launcher shows eight columns in landscape and the quick settings panel never grows taller than its window.

### Ambient light and automatic brightness

`AmbientLight` reports how bright it is around the phone; `Display.setPercent` sets the backlight. Neither
decides anything: the policy ("follow the light while auto brightness is on") is in `Main.qml`.

- **Sensor.** `SensorProxyLightBackend` (same files as the orientation backend, `shell/system/sensorproxybackend.*`)
  reads `HasAmbientLight` and `LightLevel` (lux) from `net.hadess.SensorProxy` with `GetAll` and follows
  `PropertiesChanged`. On the Mi A2 (kernel patch 0003) the sensor is the IIO device `qcom-smgr-light`
  (buffered `intensity_both`); measured 2026-11-30: `HasAmbientLight` true, 40.5 lux indoors.
- **Claiming.** The sensor only measures while somebody holds a claim: `ClaimLight` when `AmbientLight.active`
  becomes true, `ReleaseLight` when it becomes false, and the claim is repeated when the proxy restarts. While
  released `lux` is -1. A claim needs an active local session (or root); the shell runs in the seat's session.
  A missing proxy, no D-Bus or a proxy that goes away give `available` false / -1, like the orientation backend.
- **Profile.** `"ambientLight": {"backend": "iio-sensor-proxy"}`; an unknown id warns and falls back.
- **Mapping.** `brightnessForLux(lux)` in `shell/src/autobrightness.*` is pure and unit-tested
  (`tst_autobrightness`): linear in log10(lux) between 0 lux = 5 %, 10 lux = 20 %, 100 lux = 45 %,
  1000 lux = 80 % and 10000 lux and more = 100 %, monotonic, clamped to 1..100 (below 10 lux it uses
  log10(1 + lux); negative or NaN counts as 0 lux). `shouldChangeBrightness(current, target)` is true only
  when the two differ by more than `kAutoBrightnessThreshold` (5) points. QML reaches both through
  `AmbientLight.brightnessForLux(lux)` and `AmbientLight.shouldChangeBrightness(current, target)`.
- **Policy.** `Main.qml` claims the sensor (`AmbientLight.active`) only while auto brightness is on and
  `Display.screenOn`; with auto off or the screen off the sensor is released and the brightness stays where
  it is. Every 700 ms it compares the target for the current lux with `Display.percent`; the screen only
  moves when the target is more than 5 points away on two ticks in a row (a hand or shadow passing over the
  sensor changes nothing), and then glides there in 1 s with a `NumberAnimation` calling `Display.setPercent`
  (`Display.commit()` at the end). A real change shows within about two seconds.
- **Setting.** `AmbientLight.autoBrightness` is writable and kept in `QSettings` (`revive/shell`,
  `autoBrightness`). Until the user chooses it follows `AmbientLight.available` (on with a light sensor,
  off without); `Main.qml` also requires `available`, so a device without a sensor never changes. Moving the
  quick settings brightness slider by hand sets it to false (like Android); the "auto" chip next to the
  slider's sun glyph toggles it and is hidden while `AmbientLight.available` is false.

### Sensors (IIO) and the system dashboard

`Sensors` is a list model of every IIO device under `/sys/bus/iio/devices`: `ListView { model: Sensors }`. It
is what the system dashboard (`shell/qml/Dashboard.qml`) shows per sensor, and any QML app can use it the same
way. Measured on the Mi A2 (2026-11-30): `800f000.spmi:pmic@0:adc@3100`, `pm660-rradc`, `qcom-smgr-prox`,
`qcom-smgr-accel`, `qcom-smgr-mag`, `qcom-smgr-gyro`, `qcom-smgr-light`.

| role | meaning |
| --- | --- |
| `name` | the device's `name` attribute, e.g. `qcom-smgr-accel` |
| `kind` | `accel`, `gyro`, `magnetometer`, `proximity`, `light`, `voltage`, `temperature`, `other`; from the channel names (`in_accel_*`, `in_anglvel_*`, `in_magn_*`, `in_proximity*`, `in_intensity_*` / `in_illuminance*`, `in_voltage*`, `in_temp*`), else from the device name (`iioKind` in `shell/src/iio.h`) |
| `deviceState` | `ok` (values arrive), `nodata` (nothing read yet, or the device gives nothing), `inuse` (another process owns the device), `noperm` (the user may not use it). Not called `state`: a delegate that is an `Item` has that property already |
| `source` | where the shown values come from: `sysfs` (polled), `buffer` (the character device) or `proxy` (iio-sensor-proxy) |
| `channels` | list of maps `label`, `unit`, `value`, `valid`, `text`, `isBool`. `text` is the shown number (`formatIioValue`) or the proxy's text, `-` while `valid` is false; `isBool` says `value` is 0 / 1 (proximity near); the unit is `m/s²`, `rad/s`, `G`, `lx`, `mV`, `mA`, `°C` or empty (counts) |

| property | meaning |
| --- | --- |
| `active` | writable: the dashboard is open. The devices are listed again, opened and read about five times a second while true; false closes everything (buffers off, nodes closed, proxy claims released). **Sensors are only read while `active`** |
| `count`, `workingCount` | devices listed / devices that currently show values |
| `refresh()` | lists and opens again (only while active) |

How a device is read (`shell/system/iioreader.*`, the pure parts in `shell/src/iio.*` with `tst_iio`):

- **Polled** devices (those with `*_raw` / `*_input` files, e.g. `pm660-rradc`): every poll reads `in_*_raw` or
  `in_*_input`; value = (raw + offset) * scale. `in_temp` is milli degrees and shown in °C (`iioDisplayFactor`).
- **Buffered** devices (every `qcom-smgr-*`: scan elements and a buffer, no `_raw` files): on start the node
  `/dev/iio:deviceN` is opened first, then every `scan_elements/*_en` and `buffer/enable` are written. Each poll
  drains the node and decodes the newest whole record: the channel order is `scan_elements/*_index`, each
  sample's layout is its `*_type` (`parseScanType`: `le:s32/32>>0`, `be:u12/16>>4`, `le:s16/16X3>>0`), samples
  are aligned to their own size and the record to the largest sample (`recordLayout`), the timestamp channel is
  a field like the others and is not shown. A proximity or light sensor may only write a record when the value
  changes: `ok` stays once the first one arrived, before that the state is `nodata`.
- **In use**: `/dev/iio:deviceN` can only be opened once. When the open fails with `EBUSY` (iio-sensor-proxy
  holds the accelerometer or the light sensor) the state is `inuse` and the shown values are the ones the proxy
  reports: `AccelerometerOrientation` (accel), `LightLevel` (light), `ProximityNear` (proximity),
  `CompassHeading` (magnetometer), read with `GetAll` on `net.hadess.SensorProxy`. For that the service claims the
  sensor (`ClaimAccelerometer`, `ClaimLight`, `ClaimProximity`, `ClaimCompass`) on a D-Bus connection of its own,
  because the proxy keeps one claim per client and the claims of `Orientation` / `AmbientLight` on the shell's main
  connection must not be released when the dashboard closes. The claims are released when `active` turns false.
  While the dashboard reads the accelerometer directly (nobody has claimed it through the proxy, which is the
  default with the rotation locked), turning the rotation lock off makes the proxy's open fail until the dashboard
  is closed.
- A failed `open` / `write` with `EACCES` or `EPERM` gives `noperm`; any other failure `nodata`.

Permissions: the shell runs as the session user. `rootfs/etc/udev/rules.d/70-revive-iio.rules` gives
`/dev/iio:device*` to that user's seat session (`uaccess`, group `iio` as a fallback) and hands the buffer files
(`buffer/enable`, `buffer/length`, `scan_elements/*_en`, `sampling_frequency`) to group `iio` with `g+w`.
`build.sh` creates the group and puts the `phone` user in it. Nothing else is writable.

### The system dashboard

`shell/qml/Dashboard.qml` is a full-screen window like the launcher (`Main.qml` owns it: layer-shell top layer,
mapped above the launcher and the apps; the status bar and the home strip stay visible). It opens when the CPU /
RAM figures of the status bar are tapped (a tap anywhere else on the bar still pulls the shade down) and from
Settings > System (the launcher has no System tile any more); the back control closes it, and so does the home gesture. It
reads only `Revive.System`, never sysfs, and sets `Sensors.active` and `SystemStats.active` only while it is open.

One card per part, each with a badge: **works** (accent colour: it gives values), **no data** (it exists, but gives
nothing right now), **not available** (the hardware or the service is not there); a sensor can also read **in
use** (values through the proxy) or **no permission**.

| card | from | works when |
| --- | --- | --- |
| CPU | `SystemStats.cpuPercent`, `cores` (load and frequency per core, offline cores), `thermalZones` | the load is known |
| Memory | `SystemStats.memUsedMiB`, `memTotalMiB`, `memAvailableMiB`, `swapUsedMiB`, `swapTotalMiB` | the total is known; used = total - available, like `free -m` |
| Battery | `Battery`, and `SystemStats.batteryVoltageV` / `batteryCurrentMA` when the supply has them | a battery is readable |
| Display | `Display.percent`, `rotation`, `Orientation`, rotation lock | the device has a backlight |
| Sensors | one card per `Sensors` row: name, kind, badge, values (x / y / z in one row for accel, gyro and magnetometer) | the state is `ok` / `inuse` |
| Wi-Fi, Modem, Bluetooth | `Wifi`, `Modem`, `SystemStats.bluetoothPresent` | connected, registered, a controller exists |
| Audio | `Audio.volume` | always (there is no output name to read yet) |

`SystemStats` detail (read every second while `active`, nothing otherwise):

| property | meaning |
| --- | --- |
| `active` | writable: the dashboard is open; samples every 1 s instead of 2 s and reads the rest of this table |
| `memAvailableMiB` | MemAvailable, -1 when unknown |
| `swapTotalMiB`, `swapUsedMiB` | SwapTotal and SwapTotal - SwapFree; 0 / 0 without swap, -1 when unknown |
| `coreCount`, `cores` | one map per core (offline ones too): `id`, `percent` (busy share over the last second, -1 until two samples), `freqMHz` (`cpufreq/scaling_cur_freq`, -1 unknown), `maxFreqMHz` (`cpuinfo_max_freq`), `online` |
| `thermalZones` | one map per `/sys/class/thermal/thermal_zone*`: `name` (its `type`) and `tempC` (NaN when unreadable or not believable, below -100 or above 300 °C) |
| `batteryDetailAvailable`, `batteryStatus`, `batteryVoltageV`, `batteryCurrentMA` | the power supply (the one `battery.name` names, else the first of type Battery): `status`, `voltage_now` in V, `current_now` in mA (as the kernel reports it, negative while discharging); NaN when the supply has no such file |
| `bluetoothPresent` | `/sys/class/bluetooth` has an `hci*` entry |

The backend reads them through `SystemStatsBackend::readCoreTimes`, `readCoreFrequencies`, `readThermalZones`,
`readBatteryDetail` and `bluetoothPresent` (all with a "nothing" default, so a backend that does not know them
stays valid); `ProcSystemStatsBackend` also takes the sysfs root, so tests can use a temp directory. The parsers
are in `shell/src/sysstats.*` (`parseCoreTimes`, `coreBusyPercents`, `parseThermalTempC`, `parseScaledNumber`,
swap and available in `parseMeminfo`) and are covered by `tst_sysstats`.

`HardwareKeys` only reports the hardware keys; it never grabs the devices, so the compositor keeps seeing them.
What a key means is policy and stays in the shell. `Main.qml` wires it:

```qml
Connections { target: HardwareKeys
    function onPowerPressed() { Display.toggleScreen() }
    function onVolumeStep(direction) { Audio.stepVolume(direction) }
}
Connections { target: Audio; function onVolumeUpdated() { volumeOsd.show() } }
```

`Audio` runs one backend job at a time: key auto-repeat is faster than `wpctl`, so steps that arrive
meanwhile are summed and sent as one change afterwards.

It is not called `Keys`: QtQuick's attached `Keys` wins that name in QML whatever the import order, so
`Connections { target: Keys }` silently never fired (measured on the Mi A2).

## Notifications

`Notifications` makes revive-shell the notification server of the session: it owns `org.freedesktop.Notifications`
at `/org/freedesktop/Notifications` on the **session bus** (Desktop Notifications Specification 1.2), so what
Calls, Chats, Firefox or `notify-send` post ends up in the shell.

```qml
ListView { model: Notifications.model; delegate: Text { required property string summary; text: summary } }
Connections { target: Notifications; function onPosted(id) { banner.show(id) } }
Button { onClicked: Notifications.clearAll() }
```

| member | meaning |
| --- | --- |
| `model` | list model (`QAbstractItemModel*`, newest first, at most 50 entries, the oldest is dropped). Roles `notifId` (not `id`: a reserved word in QML), `appName`, `summary`, `body` (plain text), `icon` (`app_icon`, else the `image-path` hint), `actions` (the spec's flat key, label list), `urgency` (0 low, 1 normal, 2 critical), `expireTimeout` (ms as sent: -1 default, 0 never), `hasDefault` (an action with the key `default` exists) |
| `count` | number of entries (`countChanged`) |
| `serving` | the shell owns the bus name; `false` when another process had it (the model then stays empty) |
| `invokeDefault(id)` | the tap: with a `default` action sends `ActionInvoked(id, "default")`, then closes the notification with reason 2 and returns true; without one it does nothing and returns false |
| `dismiss(id)`, `clearAll()` | the user dismissed one / all: `NotificationClosed` with reason 2 for each |
| `entry(id)` | one entry as a map with the role names as keys, empty when gone |
| `bannerTimeoutMs(expireTimeout)` | how long the banner shows it: -1 gives 5000, 0 gives 0 (no auto-hide), a positive value as sent |
| `posted(id)` | signal: a notification arrived or was replaced (the banner shows it) |
| `closed(id, reason)` | signal: an entry left the list, for any reason |

D-Bus side (`shell/system/notificationsservice.*`, QtDBus):

| call | behaviour |
| --- | --- |
| `Notify(app_name, replaces_id, app_icon, summary, body, actions, hints, expire_timeout) -> id` | new id above 0; a known `replaces_id` updates that entry in place (same id, same row) and the banner shows it again; an unknown one is a new notification. Markup in `body` is reduced to plain text (tags dropped, `<br>` becomes a line break, XML entities decoded once). The `urgency` hint (a byte) is read, the other hints are ignored |
| `CloseNotification(id)` | closes the entry, `NotificationClosed(id, 3)`; an unknown id is not an error |
| `GetCapabilities() -> as` | `body`, `actions`, `persistence` |
| `GetServerInformation() -> (name, vendor, version, spec_version)` | `revive-shell`, `revive`, `0.1`, `1.2` |
| signal `NotificationClosed(id, reason)` | 2 dismissed by the user (swipe up on the banner, the cross, clear all, a tap that ran the default action), 3 closed by `CloseNotification`, 4 dropped because the list was full. Reason 1 (expired) is never sent: the list keeps a notification until it is dismissed |
| signal `ActionInvoked(id, action_key)` | only `default`, on a tap |

The object is registered first and the name after it, without queueing. When another notification daemon
already owns the name the shell logs one line (`notifications: org.freedesktop.Notifications is already owned
by another process, staying passive`) and serves nothing; stop the other daemon and restart the shell.
The singleton is created when `Main.qml` starts (it connects to `posted`), which is when the name is taken.

The bookkeeping (ids, replacing, markup, cap, close reasons) is `NotificationModel` in `shell/src`
(`revive_core`, Qt6::Core only), covered by `tst_notifications`.

In the shell (`Main.qml`, `NotificationBanner.qml`, `QuickSettings.qml`):

- **Banner.** A layer-shell overlay window below the status bar, mapped only while a notification is shown
  (a hidden banner takes no input) and not while the screen is off. It shows app name, summary and body (2
  lines) and hides itself after `bannerTimeoutMs(expireTimeout)`; hiding it does not remove the notification.
  Tap: `invokeDefault` and the banner goes away. Swipe up (more than 40 px): `dismiss`.
- **Lock screen.** While locked the banner and the quick settings list show only app name and summary, and a
  tap only hides the banner or does nothing: a locked phone must not run an app's default action.
- **Quick settings.** A section above the tiles (hidden while empty): one row per notification, tap = default
  action (and the shade closes), the cross dismisses it, "clear all" dismisses everything.

Test from a shell on the phone: `notify-send -a Chats "Anna" "hello <b>there</b>"`, or with a default action
`gdbus call --session --dest org.freedesktop.Notifications --object-path /org/freedesktop/Notifications --method org.freedesktop.Notifications.Notify test 0 "" Summary Body "['default','Open']" "{}" -1`.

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
| other sensors (proximity, magnetometer, gyroscope, ADCs) | `Sensors` lists and reads them (below); there is no dedicated singleton per sensor, the accelerometer is `Orientation`, the light sensor is `AmbientLight` |
| notifications | done: `Notifications` serves `org.freedesktop.Notifications` (see "Notifications" above); no do-not-disturb, no inline reply, no notification sounds yet |
| GPS | done: `Location` (the modem's GNSS receiver through ModemManager, see "Location" above); no map, no geoclue client API, no A-GPS assistance data yet |
