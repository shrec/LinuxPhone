# revive: vision

A universal, light Linux platform for ARM devices (phones, tablets, single-board computers, embedded
boards) whose purpose the user decides. Like the Raspberry Pi, revive provides the computing
platform, and people find uses for it that nobody planned. The world already holds a huge number of
ARM devices whose computing power goes unused. revive does not make new hardware; it gives existing
hardware a second life. It does not need to take market share from Android to succeed.

revive is built on mainline Linux and Debian, so the OS infrastructure and most applications already
exist. The work is organizing them for these devices.

## Layers

```
 phone  ·  tablet  ·  ARM SBC  ·  embedded board
 ───────────────────────────────────────────────────────────────
 Device layer      device tree · drivers · firmware · device profile (devices/<codename>/)
 revive core       Linux kernel · minimal rootfs · security · networking
 Interfaces        mobile shell · desktop shell · headless · custom apps
 Ecosystem         App Market · SDK · package manager
```

## What people can build on it

- A home automation panel from an old phone.
- A pocket computer with a full Linux environment.
- A 3D printer controller: camera, network, touch control.
- A car terminal: telemetry, diagnostics, navigation.
- Video surveillance with a local video server and no cloud service.
- An industrial terminal for machine monitoring and control (Rockchip tablets with Ethernet).

## Rules from the start

- **Minimal core.** Even the graphical environment is an optional component; headless is a first-class mode.
- **Modular hardware support.** Adding a device never changes the core architecture.
- **Privacy by design.** No mandatory account, telemetry or cloud dependency.
- **Open SDK.** Developers can write their own interface, driver or application.
- **Reproducible builds.** Anyone can build the system themselves (`./build.sh <device>`).
- **Atomic updates and rollback.** A failed update never bricks the device.
- **Community device repository.** The community adds support for new devices.

"Universal" means one shared OS and a standard way to add a device, not a promise that any ARM phone
boots. The hard parts are the phones' non-standard hardware: locked bootloaders, closed GPU and modem
firmware, device-specific camera drivers, power and sleep management, and vendor-modified kernels.

## Principles

| Area | revive |
|---|---|
| OS | Mainline Linux + Debian |
| Resource use | Minimal base services |
| Accounts | Works without any cloud account |
| Telemetry | Off by default, none in the base system |
| Data | Stored locally |
| Apps | An independent App Market plus ordinary Debian packages |
| Updates | Independent of the phone's manufacturer |
| System access | The user has full control (root, SSH, a real shell) |
| Hardware | Modular device profiles (`devices/<codename>/`) |

## App Market

One catalog, these kinds of apps:

- **Native Linux**: arm64 Debian packages, as they are today.
- **Mobile native**: apps built with the revive SDK.
- **.NET MAUI apps**: through OpenMaui, MAUI's Linux backend (docs/PORTING-MAUI.md).
- **Android apps**: APKs through the Android Translation Layer (docs/ANDROID-APPS.md).
- **Web apps**: PWAs.
- **Sandboxed apps**: isolated execution.

Before an app is installed, the market shows what it asks for: network, camera, microphone,
location, contacts and files. A per-app firewall controls each app's network traffic. Turning
telemetry off is not enough for privacy: apps need real isolation, signed packages and secure
updates.

### A market without a center (owner direction, 2026-12-02)

revive should reflect the idea behind Satoshi Nakamoto's Bitcoin: a system that serves its users,
protects their privacy and needs no one's permission. The App Market follows from that. It is
decentralized and runs on ratings and trust, not on any company's or project's server. Nobody can
take an app down for everyone, and nobody sits in the middle of a sale.

The shape this points to (a direction, nothing of it is built yet):

- **Identity is a key, not an account.** A developer is a signing key; an app is that key plus a
  package name. Users rate with their own keys and need no account either.
- **Verify, don't trust.** Every package is signed by its developer and addressed by its hash, so it
  can come from any mirror. Independent builders publish signed reproducible-build results ("I built
  this source and got this hash"), so the binary can be checked against the source.
- **The catalog is signed messages, not a database.** Releases, ratings and build results are signed
  events spread over many independent relays; anyone can run one. The market is built on Nostr
  (decided 2026-12-02), which already works this way (Zapstore publishes app releases on it).
- **Trust is personal.** A rating counts by who gave it: the user's own trusted keys first, then the
  keys they trust (a web of trust), instead of a single global score that fake accounts can buy.
- **Paying a developer goes straight to the developer** over Bitcoin Lightning, with no store
  commission. Payments come after the market itself works.
- **Private by default.** Browsing and installing send nothing about the user to anyone beyond the
  relays and mirrors asked; fetching over Tor is an option.

## The phone as a computer

With a monitor, keyboard and mouse attached (on devices with video out), the same system becomes a
full Linux desktop that runs compilers, IDEs, databases and servers. It is one OS with two
interfaces, not two systems.

## Many devices

Supporting and maintaining many phones is the most expensive part of any mobile Linux project. The
plan is a standardized device porting pipeline: for a new phone, agents study the hardware and
prepare the device tree, kernel config, driver and firmware packaging, the install image and tests.
Physical testing and closed vendor firmware stay the hard part.

## Local AI

If resource use allows, the phone runs its own assistant on the device, with no user data sent to
outside servers.

## Where we are (2026-11-28)

| Goal | Status |
|---|---|
| Mainline kernel + Debian, boot, USB SSH, Wi-Fi, GPU | done on the Mi A2 |
| Own shell: status bar, launcher, dock, home gesture, app switching | done (revive-shell on phoc) |
| Debian apps on the phone (terminal, Calls, Chats, Contacts) | running; calls and SMS wait on the modem |
| On-screen keyboard | phosh-osk-stevia, shown on text input |
| Modem (calls, SMS, data) | modem firmware crashes every ~18 s; diag-router is the lead |
| Lock screen, notifications, quick settings | next |
| SDK v0 | after the shell basics |
| App Market, permissions, per-app firewall, sandboxing | later |
| Desktop convergence | later, on phones with video out |
| More devices, porting pipeline | after the Mi A2 is complete |
| Headless mode, SBC and embedded targets | after the Mi A2; the industrial Rockchip tablets are the first candidates |
| Atomic updates with rollback | not started |
| Android tablets | same device profiles; the shell needs a tablet layout (landscape, larger scale) |
