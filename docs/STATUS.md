# Status

What revive does today on the Xiaomi Mi A2 (`xiaomi-jasmine`), what is partly there, and what is missing.
Updated as features land; the order of "Next" is the order we work in.

✅ works · 🟡 partly · ⬜ missing · ❓ not checked yet

## System

- ✅ Mainline Linux 7.2 ([sdm660-mainline](https://github.com/sdm660-mainline/linux)), Debian forky arm64, systemd. No Android, Google services, Halium or libhybris.
- ✅ zram: memory pressure slows the phone down instead of freezing it (`ZRAM_PERCENT`).
- ✅ About 1 GB of 4 GB used with the shell, keyboard, Calls and Contacts services running.
- ✅ `build.sh` builds the images in Docker; `SLIM_DOCS`, `LOCALES`, `APPS`, `ZRAM_PERCENT` tune them.
- ✅ `flash.sh` updates a running phone over USB and SSH, no button presses.
- 🟡 Prebuilt images: `tools/release.sh` publishes them on [GitHub Releases](https://github.com/shrec/LinuxPhone/releases); the first one is being built.
- ✅ CI on pushes and pull requests to main: the Python tests, and shell/ and market/ built and tested on Debian testing.
- ✅ `flash.sh` only writes to a device whose fastboot product matches the device profile (`--serial` to pick one).
- ✅ Updates without a PC ([UPDATES.md](UPDATES.md)): `sudo revive-update update` upgrades a btrfs snapshot of the running system and switches the boot slot the way the bootloader does; `rollback` goes back (or cancels a pending switch); a slot whose boot is never marked good falls back by itself. `/home` is never rolled back. Measured on the Mi A2 (update, boot of the other slot, rollback, and the automatic fallback after 6 unmarked boots). revive's own parts still come only with a new image (phase 3).
- ✅ The image carries the CA certificates, so HTTPS clients (the Market, Python, apt over https) verify servers.
- ❓ Suspend and battery life.

## Display and input

- ✅ Panel, touchscreen, brightness.
- ✅ GPU: Adreno 512 with Mesa freedreno (`FD_MESA_DEBUG=noblit`, `GSK_RENDERER=gl`).
- ✅ Auto-rotation.
- ✅ On-screen keyboard (phosh-osk-stevia), power key, volume keys.

## Shell (Qt 6 / QML on phoc)

- ✅ Home screen with pages (swipe sideways, page dots), dock, swipe up to go home.
- ✅ A starting screen with the app's icon while an app opens; it blocks other taps, and the launcher refuses the same app twice within 5 s, so a second tap no longer opens a second app. Tiles launch only on a release inside the tile, not during multi-touch.
- ✅ Desktop-only entries (GNOME Settings, IBus, Input Method, Parental Controls, Help, nm-connection-editor, a second file manager) are hidden from the home screen.
- ✅ Status bar with CPU, RAM, Wi-Fi, Bluetooth, mobile signal and battery.
- ✅ Pull-down quick settings: notifications, Wi-Fi and Bluetooth tiles, brightness and volume, rotation lock, restart, power off, and a gear that opens Settings.
- ✅ Settings panel, Android style: Wi-Fi, Bluetooth, Display, Sound, Location, Apps, Lock screen, Language, System (the system dashboard). Not reachable from the lock screen; the keyboard comes up only where text is typed.
- ✅ Notifications (banner and list), volume bar, system dashboard.
- ✅ Themes (dark, light) and languages (English, Georgian), switched live.
- ✅ One device API, [Revive.System](SYSTEM-API.md): a new phone is mostly a device profile.
- ✅ Lock screen PIN (optional): salted PBKDF2-SHA256, lockout that doubles after 5 wrong tries, set and changed in Settings > Lock screen.

## Network and audio

- ✅ Wi-Fi (iwd): scan, connect with a passphrase, forget, in Settings > Wi-Fi.
- ✅ USB network and SSH to a PC.
- ✅ Speaker, earpiece and headphone paths, microphones, PipeWire.
- ✅ Bluetooth (BlueZ, Revive.System `Bluetooth`): on/off, scan, pairing with a yes/no confirmation (the shell's pairing agent), connect, disconnect, forget, in Settings > Bluetooth. Scanning found the nearby devices on the Mi A2; pairing with a real headset is not tested yet.

## Modem

- ✅ SIM and LTE registration.
- 🟡 Calls connect both ways. Call audio (q6voice, kernel patch 0005, `q6voiced`) loads on the phone; not yet tested in a real call.
- ⬜ Mobile data (IPA v2.6L data path).
- ❓ SMS (Chats is installed).
- 🟡 GPS: the modem's GNSS engine runs (ModemManager location gps-nmea and gps-raw; NMEA sentences arrive, geoclue's modem source is on). Revive.System `Location` and Settings > Location switch it on and off and show the fix; the status bar shows a pin while it is on. Indoors there is no fix; a fix outdoors is not tested yet.

## Camera and sensors

- ✅ Camera: kernel patch 0006 (from [sdm660-mainline#267](https://github.com/sdm660-mainline/linux/pull/267)) detects all three sensors and both focus motors; libcamera's simple pipeline finds them and delivers a steady 30 fps (measured 2026-12-02: median/p90/max frame interval 33/33/33 ms), and PipeWire's camera node does 28-30 fps into a plain GStreamer pipeline. Caveat: no tuning file for IMX486/IMX376 yet, so colours and exposure are basic; the front camera and photo quality are not tuned.
- ✅ Camera app: GNOME Snapshot stuttered (6-25 fps, 1 s freezes: GTK draws its viewfinder twice, which the Adreno 512 cannot keep up with), so revive has its own, `revive-camera` (`camera/`, `camera` bundle, the dock's camera button): PipeWire camera node through GStreamer into a `qml6glsink` Qt Quick item (`GstGLQt6VideoItem`) at 1152x864 (4:3; PipeWire's camera node does not offer 1280x960 and offers 1024x768, 1152x864, 1400x1050, 1600x1200, 2048x1536; 1600x1200 once left the CSI link busy until WirePlumber restarted, so do not go higher), turned upright by the camera's `api.libcamera.rotation` (the Mi A2's cameras say 270; the viewfinder item is rotated on the GPU, the still by `videoflip` per photo), back/front switch, error text with Retry (a "no more input formats" error falls back to plain `video/x-raw`), shutter saving `~/Pictures/IMG_*.jpg` (viewfinder-sized; a JPEG that arrives after the 4 s still timeout is ignored), thumbnail opens the Image Viewer. Built and measured on the Mi A2: 29.9 fps (median 33 ms, p90 35 ms) against Snapshot's 6-25. The rotation (upright, compared with GNOME Snapshot on the same scene) and the 4:3 mode were checked on the phone, the shutter saved an upright 864x1152 JPEG. Wedge and recovery: a camera client killed mid-stream (SIGKILL, a crash; SIGTERM before the app handled it) leaves libcamera's CSI link busy (`Failed to setup link 'msm_csiphy0'[1] -> 'msm_csid0'[0]: Device or resource busy` in WirePlumber, a libcamera/WirePlumber bug: the stream of a vanished client is not torn down), so every later start of any camera client fails with "Format negotiation failed" until `systemctl --user restart wireplumber`; revive-camera now stops the stream on SIGTERM/SIGINT/SIGHUP and on a normal close, and when a start still fails with a format error after the plain fallback it restarts WirePlumber once per app start, waits up to 10 s for the cameras and retries.
- ✅ Accelerometer (auto-rotation), ambient light (patch 0003).
- ⬜ Fingerprint, NFC.

## Apps

- ✅ Any Debian app. Preinstalled: Firefox, Calls, Chats, Contacts, Calculator, Clocks, Text Editor, Image Viewer, Files, Camera (revive-camera), foot.
- ✅ Android apps run natively through the Android Translation Layer, no container and no Google services ([ANDROID-APPS.md](ANDROID-APPS.md)):
  - ✅ every app in its own bubblewrap sandbox; permission groups network, camera, audio, files;
  - ✅ the app shows up in the launcher with its own name and icon;
  - ✅ `SDK_INT` chosen from the APK's resources;
  - ✅ `revive-port` reports what an APK needs that ATL lacks.
- 🟡 Android compatibility: simple apps and games run; many bigger ones do not yet.
- ✅ Settings > Apps: every app with its icon; for a sandboxed app, a switch per permission group (it applies at the app's next start) and Remove.
- ✅ Shared .NET runtime for MAUI apps ([PORTING-MAUI.md](PORTING-MAUI.md)).
- ⬜ MAUI APKs through ATL (CoreCLR).

## App market (decentralized, on Nostr)

See [MARKET.md](MARKET.md).

- ✅ Reads Zapstore's NIP-82 app, release and asset events, so the Zapstore catalog works as is.
- ✅ Keys, signing, release, verify, publish, fetch.
- ✅ Search; trusted authors first.
- ✅ Reviews (1-5) scored by your web of trust: only people you trust, and the people they follow, count.
- ✅ Install: the APK's sha256 and signing certificate are checked, then it goes into the sandbox.
- ✅ Tor or any SOCKS5 proxy (`--tor`, `--proxy`).
- ✅ The Market app: search, app page with your trust score, install, permissions.
- ✅ Search beyond the newest 100 apps (NIP-50 on relays that support it); apps whose author published no release are hidden (`--all` shows them).
- ✅ Updates for installed apps (`updates`, `upgrade`): only from the same author and with the same APK signing certificate, permissions kept.
- ✅ Writing reviews and managing the trust list from the Market app.
- ✅ Separate sound and microphone permissions: every sandboxed app may play sound; recording needs the `microphone` grant (PipeWire's restricted socket blocks record streams; measured: playback works, recording answers "Access denied").
- ⬜ Lightning payments to developers.

## Devices

- ✅ Xiaomi Mi A2 (`xiaomi-jasmine`).
- ⬜ A second device. New devices are a `devices/<codename>/` folder ([CONTRIBUTING.md](../CONTRIBUTING.md)).

## Next

1. Updates without a PC ([UPDATES.md](UPDATES.md)): phase 3, revive's own parts (shell, market, camera, kernel) as `.deb`s in a signed apt repository; and the restart that sometimes hangs after the modem stops (a kernel bug, NF-2026-00012).
2. Touch: find why two apps sometimes open at once (a touch logger on the phone records every press).
3. Camera: still capture at full resolution and tuning files for IMX486/IMX376.
4. Call audio: test in a real call (needs a SIM in the phone).
5. Mobile data.
6. Battery: measure idle drain and suspend (needs the phone unplugged).
7. GPS: a fix outdoors.
