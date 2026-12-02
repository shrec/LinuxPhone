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
- ⬜ Updates without a PC (over the air, with rollback).
- ❓ Suspend and battery life.

## Display and input

- ✅ Panel, touchscreen, brightness.
- ✅ GPU: Adreno 512 with Mesa freedreno (`FD_MESA_DEBUG=noblit`, `GSK_RENDERER=gl`).
- ✅ Auto-rotation.
- ✅ On-screen keyboard (phosh-osk-stevia), power key, volume keys.

## Shell (Qt 6 / QML on phoc)

- ✅ Home screen, launcher, dock, swipe up to go home.
- ✅ Status bar with CPU, RAM, Wi-Fi, mobile signal and battery.
- ✅ Quick settings, notifications (banner and list), volume bar, system dashboard.
- ✅ Themes (dark, light) and languages (English, Georgian), switched live.
- ✅ One device API, [Revive.System](SYSTEM-API.md): a new phone is mostly a device profile.
- ✅ Lock screen PIN (optional): salted PBKDF2-SHA256, lockout that doubles after 5 wrong tries, set and changed in the quick settings.

## Network and audio

- ✅ Wi-Fi (iwd): scan and connect from the quick settings.
- ✅ USB network and SSH to a PC.
- ✅ Speaker, earpiece and headphone paths, microphones, PipeWire.
- 🟡 Bluetooth: the controller is detected; no on/off tile or pairing yet.

## Modem

- ✅ SIM and LTE registration.
- 🟡 Calls connect both ways. Call audio (q6voice, kernel patch 0005, `q6voiced`) loads on the phone; not yet tested in a real call.
- ⬜ Mobile data (IPA v2.6L data path).
- ❓ SMS (Chats is installed).
- ⬜ GPS.

## Camera and sensors

- ✅ Camera: kernel patch 0006 (from [sdm660-mainline#267](https://github.com/sdm660-mainline/linux/pull/267)) detects all three sensors and both focus motors; libcamera's simple pipeline finds them and captures 1280x960 at 30 fps, and Snapshot (the dock's camera button, `camera` bundle) shows a live viewfinder of the back camera. Caveat: no tuning file for IMX486/IMX376 yet, so colours and exposure are basic; the front camera and photo quality are not tuned.
- ✅ Accelerometer (auto-rotation), ambient light (patch 0003).
- ⬜ Fingerprint, NFC.

## Apps

- ✅ Any Debian app. Preinstalled: Firefox, Calls, Chats, Contacts, Calculator, Clocks, Text Editor, Image Viewer, Files, Camera (Snapshot), foot.
- ✅ Android apps run natively through the Android Translation Layer, no container and no Google services ([ANDROID-APPS.md](ANDROID-APPS.md)):
  - ✅ every app in its own bubblewrap sandbox; permission groups network, camera, audio, files;
  - ✅ the app shows up in the launcher with its own name and icon;
  - ✅ `SDK_INT` chosen from the APK's resources;
  - ✅ `revive-port` reports what an APK needs that ATL lacks.
- 🟡 Android compatibility: simple apps and games run; many bigger ones do not yet.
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
- ⬜ Separate sound and microphone permissions.
- ⬜ Lightning payments to developers.

## Devices

- ✅ Xiaomi Mi A2 (`xiaomi-jasmine`).
- ⬜ A second device. New devices are a `devices/<codename>/` folder ([CONTRIBUTING.md](../CONTRIBUTING.md)).

## Next

1. Call audio: test in a real call (needs a SIM in the phone).
2. Camera: a libcamera pipeline and a camera app.
3. Mobile data.
4. Battery: measure idle drain and suspend.
5. Market: separate sound and microphone permissions.
6. Updates without a PC.
7. Bluetooth tile and pairing.
