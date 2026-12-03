<p align="center"><img src="assets/logo.svg" width="320" alt="revive"></p>

# revive: Linux for old Android phones

<p align="center">
  <a href="https://github.com/shrec/LinuxPhone/actions/workflows/ci.yml"><img src="https://github.com/shrec/LinuxPhone/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/shrec/LinuxPhone?color=39ff88" alt="License: MIT"></a>
  <a href="https://github.com/shrec/LinuxPhone/commits/main"><img src="https://img.shields.io/github/last-commit/shrec/LinuxPhone?color=39ff88" alt="Last commit"></a>
  <a href="https://github.com/shrec/LinuxPhone/stargazers"><img src="https://img.shields.io/github/stars/shrec/LinuxPhone?style=flat&color=39ff88" alt="GitHub stars"></a>
  <img src="https://img.shields.io/badge/kernel-mainline%207.2-0b120d" alt="Kernel: mainline Linux 7.2">
  <img src="https://img.shields.io/badge/userland-Debian%20forky-A81D33?logo=debian&logoColor=white" alt="Userland: Debian forky">
  <img src="https://img.shields.io/badge/arch-arm64-0b120d" alt="Architecture: arm64">
  <img src="https://img.shields.io/badge/shell-Qt%206%20%2F%20QML-41CD52?logo=qt&logoColor=white" alt="Shell: Qt 6 / QML">
  <img src="https://img.shields.io/badge/Wayland-phoc%20(wlroots)-FFBC00?logo=wayland&logoColor=black" alt="Wayland: phoc (wlroots)">
  <img src="https://img.shields.io/badge/device-Xiaomi%20Mi%20A2-FF6900?logo=xiaomi&logoColor=white" alt="Device: Xiaomi Mi A2">
  <img src="https://img.shields.io/badge/Google-none-0b120d" alt="No Google services">
  <a href="CONTRIBUTING.md"><img src="https://img.shields.io/badge/PRs-welcome-39ff88" alt="PRs welcome"></a>
  <a href="https://github.com/shrec/AIWorkHub"><img src="https://img.shields.io/badge/built%20with-AIWorkHub-7c3aed" alt="Built with AIWorkHub"></a>
</p>

*Your phone's second life.* **revive** is an open-source mobile Linux distribution that replaces
Android on old smartphones. The phone boots a mainline Linux kernel and a plain Debian userland:
no Android, no Google services, no Halium or libhybris, no accounts, no telemetry. Every Debian
package runs on it, and revive adds its own touch shell on top.

Goal: keep working phones out of the landfill and turn them into private, hackable pocket
computers, small servers or embedded devices. The design is a light, universal ARM platform:
phones first, then tablets, single-board computers and industrial devices
([docs/VISION.md](docs/VISION.md)).

Android apps run too, natively and sandboxed, without Google. They come from a **decentralized app
market** with no central server: apps are signed Nostr events, and ratings come from the people you
trust ([docs/MARKET.md](docs/MARKET.md)).

<p align="center">
  <img src="docs/screenshots/2026-12-02-home-android-apps.png" width="180" alt="revive home screen with Android apps (Zapstore, RecyclerView Sample) and the Market app next to Debian apps">
  <img src="docs/screenshots/2026-12-02-market-search.png" width="180" alt="the revive Market app searching Nostr relays for apps">
  <img src="docs/screenshots/2026-12-02-market-app.png" width="180" alt="an app page in the Market: version, size, web-of-trust score and Install">
  <img src="docs/screenshots/2026-12-02-android-flower-finder.png" width="180" alt="an Android app (Kotlin RecyclerView sample) running natively in the revive-android sandbox">
</p>
<p align="center">
  <img src="docs/screenshots/2026-12-02-home-pages.png" width="180" alt="revive home screen: app pages with page dots above the dock">
  <img src="docs/screenshots/2026-12-02-quick-settings.png" width="180" alt="pull-down quick settings: Wi-Fi and Bluetooth tiles, a gear for Settings, brightness, volume, rotation lock, restart and power off">
  <img src="docs/screenshots/2026-12-03-settings.png" width="180" alt="the Settings panel: Wi-Fi, Bluetooth, Location, Display, Sound, Apps, Lock screen, Language, System">
  <img src="docs/screenshots/2026-12-02-camera-app.png" width="180" alt="revive's camera app: upright 30 fps viewfinder, shutter and the last photo's thumbnail">
</p>
<p align="center">
  <img src="docs/screenshots/2026-12-03-settings-pages.png" width="540" alt="the Settings pages: the list, Location, Display (brightness, rotation, theme), Sound, Apps, Lock screen, Language, System">
</p>
<p align="center">
  <img src="docs/screenshots/2026-12-01-notifications-banner.png" width="180" alt="a notification banner on revive">
  <img src="docs/screenshots/2026-11-29-terminal-keyboard.png" width="180" alt="foot terminal with the on-screen keyboard">
  <img src="docs/screenshots/2026-11-29-home-light-ka.png" width="180" alt="revive light theme, home screen in Georgian">
</p>

More screenshots, in date order: [docs/screenshots/](docs/screenshots/).

## What works

✅ works · 🟡 partly · ⬜ not yet. Measured on the Xiaomi Mi A2. Details, and the order we work in next:
[docs/STATUS.md](docs/STATUS.md).

**System**
- ✅ Mainline Linux 7.2 ([sdm660-mainline](https://github.com/sdm660-mainline/linux)), Debian forky arm64, systemd. No Android, Google services, Halium or libhybris
- ✅ About 1 GB of 4 GB used with the shell and the phone services running; zram instead of freezes
- ✅ `build.sh` builds the images in Docker; `flash.sh` updates a running phone over USB with no button presses
- ✅ CI builds and tests the shell, the Market and the Python tools on every push
- 🟡 Prebuilt images on GitHub Releases (`tools/release.sh`); the first release is being built
- ✅ Updates without a PC, with automatic rollback: `sudo revive-update update` ([docs/UPDATES.md](docs/UPDATES.md)); revive's own parts as packages are next
- ⬜ Suspend and battery life measured

**Display, touch and shell**
- ✅ Panel, touchscreen, brightness (and auto-brightness), GPU (Adreno 512, Mesa freedreno), auto-rotation
- ✅ On-screen keyboard, power key, volume keys
- ✅ revive-shell (Qt 6 / QML on phoc): home screen with pages, dock, status bar with CPU/RAM/battery, notifications, swipe up to go home
- ✅ A starting screen while an app opens, so a second tap cannot start a second app
- ✅ Pull-down quick settings: Wi-Fi and Bluetooth tiles, brightness and volume, rotation lock, restart, power off
- ✅ Settings panel (from the gear in the quick settings): Wi-Fi, Bluetooth, display, sound, lock screen, language, system
- ✅ Lock screen PIN (salted PBKDF2, a lockout that grows after wrong tries)
- ✅ Themes (dark, light) and languages (English, Georgian), switched live
- ✅ One device API, [Revive.System](docs/SYSTEM-API.md): a new phone is mostly a device profile

**Network, sound and radios**
- ✅ Wi-Fi (iwd): scan, connect, forget
- ✅ USB network and SSH to a PC
- ✅ Bluetooth (BlueZ): on/off, scan, pairing with a yes/no confirmation, connect, forget
- ✅ Speaker (clean at full volume), earpiece, headphones, microphones, PipeWire
- ✅ SIM and LTE registration; calls connect both ways
- 🟡 Call audio: the q6voice path loads, not yet tested in a real call
- 🟡 GPS: the modem's GNSS engine runs (ModemManager, geoclue); a position fix outdoors is not tested yet
- ⬜ Mobile data (IPA v2.6L data path)
- ⬜ Fingerprint, NFC

**Camera**
- ✅ All three cameras (two back, one front) through libcamera at 30 fps
- ✅ revive's own camera app: a smooth 30 fps viewfinder, back/front switch, photos to `~/Pictures` (GNOME Snapshot stuttered on this GPU)
- 🟡 Picture quality: colours and exposure are basic (no tuning files for the sensors yet); photos are viewfinder-sized, 1152x864

**Apps**
- ✅ Any Debian app. Preinstalled: Firefox, Calls, Chats, Contacts, Calculator, Clocks, Text Editor, Image Viewer, Files, Camera, foot
- ✅ Android apps run natively through the [Android Translation Layer](https://gitlab.com/android_translation_layer/android_translation_layer), each in its own sandbox that only gets the permissions you grant (network, camera, microphone, files) ([docs/ANDROID-APPS.md](docs/ANDROID-APPS.md))
- 🟡 Android compatibility: simple apps and games run; many bigger apps do not yet
- ✅ Decentralized app market on Nostr, no server and no accounts: search, web-of-trust ratings and reviews, verified installs, updates, Tor ([docs/MARKET.md](docs/MARKET.md))
- ⬜ Lightning payments to app developers

| Device | Codename | Kernel | Status |
|---|---|---|---|
| Xiaomi Mi A2 | `xiaomi-jasmine` | sdm660-mainline 7.2 | daily-driver work in progress; see the table above |

New phones are added as a `devices/<codename>/` folder ([CONTRIBUTING.md](CONTRIBUTING.md)). The shell
talks to hardware only through one device API, [Revive.System](docs/SYSTEM-API.md), so a port mostly
means a device profile, not shell code. Hardware below that layer goes through the standard Linux interfaces, and a
chip without a driver gets a new open one that goes upstream ([docs/DRIVERS.md](docs/DRIVERS.md)). Themes and
translations: [docs/CONTRIBUTING-THEMES-AND-LANGUAGES.md](docs/CONTRIBUTING-THEMES-AND-LANGUAGES.md).

## Built with AIWorkHub

revive is developed with [AIWorkHub](https://github.com/shrec/AIWorkHub), an open-source, local-first
control plane for multi-model AI coding agents in VS Code and MCP. A manager agent plans the work as
task cards with exact write scopes, worker agents implement them in isolated worktrees, reviewer
agents check them, and every change is built and measured on the real phone before it lands on
`main`. The kernel debugging, device bring-up and on-phone testing in this repository were done this
way, with a human owner setting direction.

## Build

To skip the build, [download a prebuilt image](#download-a-prebuilt-image) instead: no Docker needed.

Needs Docker (Docker Desktop on Windows/macOS). On a Linux host, enable arm64 emulation once:
`docker run --privileged --rm tonistiigi/binfmt --install arm64`.

```sh
./build.sh xiaomi-jasmine        # → out/xiaomi-jasmine/{boot.img,rootfs.img,vbmeta.img}
```

On Windows, run this from Git Bash or WSL. The first build downloads the kernel and Debian, which takes a while.
Later builds reuse the `linuxphone-work` Docker volume.

`rootfs.img` is a btrfs image for the `userdata` partition: the system is the subvolume `@revive/root-1`, `/home` is
the subvolume `@home`, and the file `revive/slots` names the system subvolume each boot slot mounts
(see [docs/UPDATES.md](docs/UPDATES.md)). Flashing it replaces everything on `userdata` once.

### Build options

Four options tune the Debian system. Set them in the environment
(`SLIM_DOCS=0 APPS="firefox calls" ./build.sh xiaomi-jasmine`) or in `devices/<name>/device.conf`;
the environment wins. The build log prints the chosen values (`== build options: ...`).

| Option | Default | Effect |
|---|---|---|
| `SLIM_DOCS` | `1` | Do not install `/usr/share/doc`, `man`, `info` and `help`. `/usr/share/doc/*/copyright` stays, for license compliance. `0` installs everything. |
| `LOCALES` | `en ka` | Space-separated languages kept under `/usr/share/locale`: each one and its variants (`en`, `en_GB`, `ka@...`), plus `locale.alias`. `all` keeps everything. |
| `APPS` | `firefox calls chats contacts calculator clocks editor viewer files camera` | App bundles to preinstall. `APPS=""` builds a minimal image. Core system packages (shell, compositor, keyboard, network, modem, audio) are always installed. The extra bundles `android` (Android apps, large, slow first build), `dotnet` (shared .NET runtime for MAUI apps, 35 MB download) and `tor` (a local Tor daemon for `revive-market --tor`) are only installed when you list them; see below. |
| `ZRAM_PERCENT` | `50` | Compressed swap in RAM (zram), sized at this percent of RAM, zstd, swap priority 100. Installs `systemd-zram-generator`, writes `/etc/systemd/zram-generator.conf` and sets `vm.swappiness=100` in `/etc/sysctl.d/99-revive-zram.conf`. `0` adds none of these. |

Why `ZRAM_PERCENT`: the Mi A2 has 4 GB of RAM and no swap. A compile plus Firefox filled it; with
nothing to page out, the kernel thrashed the page cache and the phone froze, SSH silent for minutes.
With zram, cold pages are compressed in RAM, so memory pressure slows the phone down instead of
freezing it. Trade-off: compression costs CPU time, and the compressed pages still occupy RAM
(zstd typically gives about 2-3x), so it stretches memory but is no replacement for it. `0` skips it.
The kernel needs `CONFIG_ZRAM` and zstd support (`CONFIG_ZRAM_BACKEND_ZSTD`, `CONFIG_CRYPTO_ZSTD`) in
`devices/<name>/kernel.config` or the defconfig; verify on the phone with `swapon --show` and `zramctl`.

App bundles and their packages:

| Bundle | Packages |
|---|---|
| `firefox` | `firefox-esr`, `firefox-esr-mobile-config` (and the `revive-firefox-defaults` step, only when Firefox is built in) |
| `calls` | `gnome-calls`, `callaudiod` |
| `chats` | `chatty` |
| `contacts` | `gnome-contacts` |
| `calculator` | `gnome-calculator` |
| `clocks` | `gnome-clocks` |
| `editor` | `gnome-text-editor` |
| `viewer` | `loupe` |
| `files` | `portfolio-filemanager` |
| `camera` | `gstreamer1.0-qt6`, `gstreamer1.0-pipewire`, `gstreamer1.0-plugins-base`, `gstreamer1.0-plugins-good` (`jpegenc`), `gstreamer1.0-gl`, `xdg-utils`, `pipewire-libcamera`, `gstreamer1.0-libcamera`, and revive's own camera app `revive-camera` (`camera/`, built from source; the dock's camera button): upright 4:3 viewfinder (1152x864, 29.9 fps measured on the Mi A2; turned by the camera's `api.libcamera.rotation`, rotation and the 4:3 mode checked on the phone) from PipeWire's camera node, camera switch, shutter saving `~/Pictures/IMG_*.jpg`, thumbnail opens the Image Viewer. It replaces GNOME Snapshot, whose GTK viewfinder is drawn twice and stutters on the Adreno 512. libcamera's software ISP, no tuning file for IMX486/IMX376 yet, so colours and exposure are basic |
| `android` | The Android Translation Layer (runs Android APKs), built from source, plus the Debian libraries it needs. Not in the default `APPS`. |
| `dotnet` | The pinned shared .NET 11.0.0 runtime (linux-arm64) in `/usr/lib/dotnet`, plus `libssl3t64`, `zlib1g`, `libstdc++6`. Not in the default `APPS`. |
| `tor` | The Debian `tor` package; its service listens on `127.0.0.1:9050`, where `revive-market --tor` connects ([docs/MARKET.md](docs/MARKET.md)). Not in the default `APPS`. |

`android` lets Android apps run natively on revive (no container, no Google services); see
[docs/ANDROID-APPS.md](docs/ANDROID-APPS.md) for what works. revive applies local ATL patches from
`tools/atl/patches` on top of the pinned ATL commit until they are upstream; the one there now
(`0001-FragmentTransaction-move-added-fragments-only-as-far`, fragment lifecycle) fixes the androidx
"Restarter must be created only during owner's initialization stage" abort. Patches count as pins:
adding, removing or changing one rebuilds ATL. It costs about 190 MB compressed
(`atl-stage.tar.gz`; 240 files) plus its runtime packages. The first build takes several hours: it
compiles ART and the Android libraries natively for arm64, which under qemu on a PC is slow, and
cannot be done on the phone (4 GB of RAM). Enable it with `APPS="firefox calls ... android"` (add it
to the other bundles you want; it is not implied by them). The build is split in two:

- The host side runs `tools/atl` (`docker build --platform linux/arm64 -t revive-atl tools/atl`, then
  `docker run` of that image) when `out/atl/atl-stage.tar.gz` is missing or `out/atl/versions.txt`
  does not match the commits pinned in `tools/atl/build-atl.sh`. It writes `out/atl/atl-stage.tar.gz`,
  `out/atl/runtime-packages.txt` (Debian packages the staged files need, derived with `ldd` and `dpkg -S`)
  and `out/atl/versions.txt`.
- The image build then installs the packages from `runtime-packages.txt` and extracts the stage into the rootfs.

Caches: the Docker volume `revive-atl-work` (sources, build trees, finished-component markers; an
interrupted build resumes there) and `out/atl/`. To rebuild, delete `out/atl`: the next build runs
`tools/atl` again and reuses the finished components in the volume. When any pin changed, the stage
is started over and every component is rebuilt against the new ones (incrementally, from the build
trees kept in the volume). For a clean rebuild from scratch also run `docker volume rm revive-atl-work`.

`dotnet` installs the shared .NET runtime, so .NET MAUI apps (OpenMaui, MAUI's Linux backend) can be
published framework-dependent: 48 MB instead of 135 MB self-contained. See
[docs/PORTING-MAUI.md](docs/PORTING-MAUI.md) for how to port and install such an app. It is not in the
default `APPS`; enable it with `APPS="firefox calls ... dotnet"`.

- Size: a 35 MB download (35,716,289 bytes), 87 MB on disk in `/usr/lib/dotnet`.
- Pinned version: .NET runtime 11.0.0, linux-arm64 (`DOTNET_RUNTIME_URL` and `DOTNET_RUNTIME_SHA512` at the top of the bundle code in `build.sh`).
  The build downloads it with `curl` inside the build container, checks it with `sha512sum -c` and stops on a mismatch.
- Installed as: `/usr/lib/dotnet` (root-owned), `/usr/bin/dotnet` symlink, and `/etc/dotnet/install_location`
  (`/usr/lib/dotnet`), so framework-dependent apps start without `DOTNET_ROOT`.
- Native dependencies: `libssl3t64`, `zlib1g` and `libstdc++6` are listed with the bundle; libicu already comes with Qt, and the build fails if it is ever absent.
- To bump: take the new linux-arm64 runtime URL and its sha512 from
  [releases.json](https://builds.dotnet.microsoft.com/dotnet/release-metadata/11.0/releases.json) and replace both
  variables in `build.sh`. The runtime is cached on the `linuxphone-work` volume and re-checked against the pinned sha512 every build.

Measured in the built image (`/work/xiaomi-jasmine/rootfs`, 1.8 GB, 698 packages):

| What | Size | Option |
|---|---|---|
| `/usr/share/locale` | 196 MB | `LOCALES` |
| `/usr/share/doc` | 40.5 MB | `SLIM_DOCS` |
| `/usr/share/help` | 11.6 MB | `SLIM_DOCS` |
| `/usr/share/man` | 10 MB | `SLIM_DOCS` |
| `/usr/share/info` | 0.6 MB | `SLIM_DOCS` |
| `firefox-esr` | 273 MB | `APPS` (`firefox`) |

Other big packages, for orientation: GNOME Contacts and Calls pull `libwebkit2gtk` (97 MB) and
`libjavascriptcoregtk` (30 MB) through `libedataserverui`, so dropping `contacts` and `calls` saves
those too. `gstreamer1.0-plugins-bad` pulls `onnxruntime` and `dnnl` (about 44 MB), and is not
tied to an app bundle.

The docs and locale rules are dpkg `path-exclude`/`path-include` lines that live in the image under
`/etc/dpkg/dpkg.cfg.d/` (mmdebstrap writes them to `99mmdebstrap`), so later `apt install` runs on
the phone stay slim too. To undo them on a running phone, delete that file, then reinstall the
packages whose files you want back:

```sh
grep -l path-exclude /etc/dpkg/dpkg.cfg.d/* | xargs sudo rm   # as phone, with sudo
sudo apt install --reinstall <package>                        # e.g. the app whose man page or translation you miss
```

`apt install --reinstall $(dpkg-query -f '${binary:Package} ' -W)` restores everything, but
needs the space and a network connection.

## Install (Xiaomi Mi A2)

> **This erases everything on the phone**, and Android is gone until you reflash Xiaomi's stock
> fastboot ROM (`flash_all`).

Unlock the bootloader once, then flash a [prebuilt image](#download-a-prebuilt-image) or
[your own build](#flash-your-own-build).

### Unlock the bootloader

Once per phone, whichever image you flash afterwards.

1. In Android: Settings → About → tap *Build number* 7× → Developer options → enable *OEM unlocking* and *USB debugging*.
2. Unlock the bootloader (confirm on the phone with the volume and power keys):
   ```sh
   adb reboot bootloader
   fastboot flashing unlock
   ```

### Download a prebuilt image

Each release on [GitHub Releases](https://github.com/shrec/LinuxPhone/releases) is the image of one device, tagged
`<codename>-YYYY.MM.DD` (for example `xiaomi-jasmine-2026.12.02`). No Docker and no build needed.
[Unlock the bootloader](#unlock-the-bootloader) first, then:

1. Download `boot.img`, `vbmeta.img`, `rootfs.img.xz` and `SHA256SUMS` into one folder.
2. In that folder, check the files and unpack the root filesystem. `SHA256SUMS` covers the `.xz` and `unxz`
   removes it, so check first:
   ```sh
   sha256sum -c SHA256SUMS      # every line must say OK
   unxz rootfs.img.xz           # leaves rootfs.img, which fastboot flashes as it is
   ```
3. Flash and boot, from that folder:
   ```sh
   fastboot reboot bootloader
   fastboot flash --slot=all vbmeta vbmeta.img
   fastboot flash --slot=all boot   boot.img
   fastboot flash userdata          rootfs.img
   fastboot reboot
   ```

### Flash your own build

[Unlock the bootloader](#unlock-the-bootloader) first. The commands use the images that `./build.sh` leaves in
`out/xiaomi-jasmine/` (see [Build](#build)).

1. Test the kernel without flashing anything. The kernel log should scroll on the screen, then stop at
   "rootfs not found", which is expected because nothing is flashed yet:
   ```sh
   fastboot boot out/xiaomi-jasmine/boot.img
   ```
2. Flash and boot:
   ```sh
   fastboot reboot bootloader
   fastboot flash --slot=all vbmeta out/xiaomi-jasmine/vbmeta.img
   fastboot flash --slot=all boot   out/xiaomi-jasmine/boot.img
   fastboot flash userdata          out/xiaomi-jasmine/rootfs.img
   fastboot reboot
   ```

### Updating

Once revive runs on the phone, update it with no button presses. Connect it over USB and run:

```sh
./flash.sh xiaomi-jasmine
```

The script reboots the phone into fastboot over SSH (`phone@172.16.42.1`, sudo asks for the phone's
password), flashes boot and userdata, then boots the new kernel with `fastboot boot`. Use `--host user@ip`
for another address.

`flash.sh` only writes to a device whose `fastboot getvar product` is listed in the device profile's
`FASTBOOT_PRODUCTS`, and addresses it with `fastboot -s SERIAL`. Other fastboot devices on the PC are left
alone. If several connected devices match, it stops and asks for `--serial`.

- `--serial SERIAL` picks the fastboot device explicitly (it must still match `FASTBOOT_PRODUCTS`).
- `--boot-only` test-boots `boot.img` and writes nothing.
- `--no-userdata` keeps the phone's data and only updates the kernel.

If the phone does not answer SSH, the script asks you to hold Power + Volume Down and keeps waiting.
vbmeta is flashed once at install and is not touched here.

The phone can also update itself, with no PC: `sudo revive-update update` runs `apt-get full-upgrade` in a snapshot of the
running system (the running system is not touched), writes the result to the other boot slot and makes that slot the next
boot by switching the active slot the way the bootloader does, in the partition table (`sgdisk`; `qbootctl -s` does not
work on this phone); a restart finishes it. If the new system does not come up, the bootloader falls back to the old one
by itself (only `revive-boot-ok`, a minute after boot and only if the shell is running, marks a boot good);
`sudo revive-update rollback` goes back by hand (or cancels a switch that no restart has followed yet), and
`sudo revive-update status` shows both slots and checks the partition table. See [docs/UPDATES.md](docs/UPDATES.md)
(phase 2 of 4: built; the update, the restart, the rollback and the fallback were measured on the Mi A2).

## Use

- **On the phone:** log in on the console with the on-screen keyboard.
- **Over USB:** the phone shows up as a USB network adapter and gives your computer an address.
  ```sh
  ssh phone@172.16.42.1
  ```

If SSH doesn't connect, run `usbinfo` on the phone. It shows the USB link state.

The phone boots into revive-shell. Swipe up from the bottom edge to go home. If the shell keeps crashing, tty1 falls back to the text console.

The default login is `phone` / `1234`. **Change it** with `passwd`. Each phone generates its own SSH host
keys on first boot.

## Layout

```
build.sh                 builds kernel, rootfs, initramfs and images for one device
Dockerfile               the build environment
tools/atl/               builds the Android Translation Layer for the `android` APPS bundle (docs/ANDROID-APPS.md);
                         revive-android installs and runs APKs in a bubblewrap sandbox
tools/revive-port/       revive-port: reports what an APK needs that ATL lacks (docs/ANDROID-APPS.md)
tools/market/            revive-market: the decentralized app market on Nostr (docs/MARKET.md)
tools/update/            revive-update: updates the phone from itself into the other boot slot, and goes back if that fails (docs/UPDATES.md)
market/                  the Market app (Qt Quick), a touch front end for revive-market
camera/                  revive-camera (Qt Quick + GStreamer): PipeWire's camera into a qml6glsink item; skipped where GStreamer is missing
flash.sh                 updates a running phone over USB (reboot to fastboot, flash, boot)
tools/release.sh         packages out/<device> and publishes it as a GitHub release (xz rootfs, SHA256SUMS, notes)
.github/workflows/ci.yml runs the Python tests, and builds and tests shell/ and market/, on pushes and pull requests to main
shell/                   revive-shell (Qt 6 / QML layer-shell client on phoc); ./shell/dev-deploy.sh builds it on a phone
shell/system/            Revive.System, the device API (battery, display, power, keys, audio, ...)
devices/<codename>/      everything device-specific (see CONTRIBUTING.md)
rootfs/                  files copied into every device's rootfs
```

## Credits

revive stands on the work of others. Thank you:

- **[sdm660-mainline](https://github.com/sdm660-mainline)**: the mainline Linux kernel for SDM660/SDM636 phones that revive boots, including the Mi A2 device tree and the Qualcomm sensor manager (qcom_smgr) drivers.
- **[Gianluca Boiano (@M0Rf30)](https://github.com/M0Rf30)**: the Mi A2 camera work (Sony IMX486 and IMX376 drivers, DW9763 actuator, SDM660 CAMSS fixes; [sdm660-mainline#267](https://github.com/sdm660-mainline/linux/pull/267), [#270](https://github.com/sdm660-mainline/linux/pull/270)).
- **[@setotau](https://github.com/setotau)**: IPA v2.6L support that gives the modem its data path ([sdm660-mainline#250](https://github.com/sdm660-mainline/linux/pull/250)).
- **[linux-msm](https://github.com/linux-msm)**: rmtfs, tqftpserv, qrtr and diag-router, which keep the Qualcomm modem alive.
- **[Phosh](https://phosh.mobi)** project: phoc, the compositor revive-shell runs on, and the phosh-osk-stevia on-screen keyboard; **GNOME** and **Purism**: Calls and Chats.
- **[postmarketOS](https://postmarketos.org)** and the mobile Linux community: years of groundwork on mainline phones.
- **[Debian](https://www.debian.org)**: the userland and every package revive installs.

## License

MIT, see [LICENSE](LICENSE). The Linux kernel and Debian packages keep their own licenses.
