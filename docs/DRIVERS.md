# Drivers: one interface, many devices

revive runs on many ARM devices. What differs between them must sit behind interfaces that look the same everywhere,
so that a new device needs implementations, not new APIs. Linux already gives most of these interfaces; revive adds
one more on top ([SYSTEM-API.md](SYSTEM-API.md)). This page says which interface each kind of hardware uses, and how a
missing driver gets written, so that it lands in Linux and helps every device with the same chip, not only revive.

## The layers

```
apps and the shell        Revive.System: Battery, Display, Wifi, Modem, Sensors, Location ...   revive's own API
        |                 (shell/system, one backend per device kind, picked from the device profile)
standard Linux services   ModemManager, iio-sensor-proxy, PipeWire + WirePlumber, libcamera,    shared with every
        |                 BlueZ, iwd, fprintd + libfprint, UPower, geoclue                       Linux phone/PC
kernel subsystems         input, IIO, ALSA/ASoC, V4L2 + media controller, power_supply,          the driver
        |                 LED, regulator, remoteproc, QMI/QRTR                                    interface
drivers                   one per chip: nt36672a (touch), tas2557 (amp), imx486 (camera) ...     many devices
        |
device tree               says which chips a board has and how they are wired               devices/<codename>/
```

Every layer has one interface and many implementations:
- A touch controller driver only talks to the kernel's `input` subsystem. It never talks to the shell.
- A gyroscope driver only exposes an `IIO` device. iio-sensor-proxy and Revive.System work with any IIO gyroscope.
- A new phone is mostly a device tree plus a device profile. Its chips reuse the drivers that already exist.

The rule: a driver implements the **standard kernel interface** of its kind. revive never invents a private driver
framework. A driver that uses the standard interface can go upstream, and every distribution then ships it.
A driver behind a private one stays ours alone.

| hardware | kernel interface | service above it | Revive.System |
| --- | --- | --- | --- |
| touchscreen, keys, haptics | input (+ force feedback) | libinput (in phoc) | HardwareKeys |
| accelerometer, gyroscope, light, proximity, magnetometer | IIO | iio-sensor-proxy | Sensors, Orientation, AmbientLight |
| speaker, earpiece, microphones | ALSA/ASoC + UCM | PipeWire, WirePlumber | Audio |
| cameras | V4L2 + media controller | libcamera (+ a tuning file per sensor) | (camera app) |
| battery, charger | power_supply | UPower | Battery |
| modem, GNSS | remoteproc, QRTR/QMI, IPA | ModemManager, geoclue | Modem, Location |
| Wi-Fi, Bluetooth | cfg80211/mac80211, HCI | iwd, BlueZ | Wifi, Bluetooth |
| fingerprint | SPI (no kernel class) | fprintd + libfprint (one driver per sensor) | (planned) |

## When a driver is missing

Where a chip has no Linux driver, revive writes one from scratch, as open source, and sends it upstream. The
information comes from these sources, in this order (cheapest first):

1. **The vendor's GPL kernel source.** Android kernels are Linux, so the vendor must publish them (for the Mi A2:
   Xiaomi's open-source kernel tree). Its old driver shows the registers and the power-up sequence. The new driver is
   written for the current kernel, in its style, against the standard interface above.
2. **Datasheets and application notes** of the chip, where they are public.
3. **Observing Android.** Most sensors and controllers sit on I2C or SPI. While the stock system runs, record what its
   driver writes and reads (ftrace i2c/spi events, `i2cdump`). On an A/B phone one slot can keep stock Android as a lab
   while revive runs from the other.
4. **Studying a closed library**, only when nothing else tells how the chip works, and only to learn the protocol.

Two people, or two agents, keep this clean ("clean room"):
- one writes down what the chip does: registers, sequences, data formats, in `docs/hw/<chip>.md`;
- the other writes the driver from that description.

Never copy disassembled code, never use leaked source, and never get around a protection (DRM, signed firmware,
someone else's locked bootloader).

Firmware that runs on the chips themselves (modem, audio DSP, Wi-Fi, video) is not rewritten. It is read at runtime
from the phone's own partitions (`qcom-firmware` on the Mi A2) and never shipped in revive's images.

## From driver to everyone

1. The driver and its device tree binding go to the device's mainline tree first (for the Mi A2:
   [sdm660-mainline](https://github.com/sdm660-mainline/linux)), as a patch under `devices/<codename>/patches/`
   until it is merged.
2. Then upstream: the subsystem's mailing list (LKML), following the kernel's submission rules.
3. Userspace parts go to their projects: a libcamera tuning file, a libfprint driver, an ALSA UCM profile.

A chip done once this way works on every device that carries it. The device porting pipeline ([VISION.md](VISION.md))
reuses it from there.

## Open on the Mi A2

- Camera tuning for IMX486 and IMX376 (libcamera): colours and exposure are basic today.
- Fingerprint sensor (SPI, a libfprint driver; part of the matching may sit in TrustZone).
- Mobile data (IPA v2.6L data path in the kernel).
- A restart that sometimes hangs after the modem stops (IPA/modem teardown, NF-2026-00012).
