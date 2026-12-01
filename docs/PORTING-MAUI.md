# Porting a .NET MAUI app to revive

You can run a .NET MAUI app on revive natively, as a normal Linux program, by adding a Linux head to
it with [OpenMaui](https://github.com/open-maui/maui-linux). OpenMaui is MAUI's Linux backend: it draws
with SkiaSharp and talks to Wayland directly, so the app runs on revive's compositor (phoc) with no
extra packages. This page is for an app developer and says what was measured and what was not.

## What works

Measured on the Xiaomi Mi A2 (2026-12-02, phoc/Wayland, scale 3) with the template app from
`dotnet new openmaui-linux-xaml -n OmHello` (OpenMaui.Linux.Templates; OpenMaui.Controls.Linux
11.0.10.4, `net11.0`, SkiaSharp, native Wayland):

- **Self-contained publish** (`dotnet publish -c Release -r linux-arm64 --self-contained`): 135 MB.
  It runs on the phone directly on phoc, with no extra packages.
- **UI**: the label, button, checkbox, entry and slider render.
- **Window scale**: handled. The app logged `Scale 1 -> 3: logical 360x664, buffer 1080x1992`.
- **Touch**: with Pressed, Released and Clicked logged, each tap gave exactly one of each, and two taps
  gave "Clicked 2 times" with the slider untouched. One earlier run showed "Clicked 5 times" after two
  taps and a moved slider. It did not reproduce in three later runs, so it is not a bug we can show.
- **Framework-dependent publish** (`dotnet publish -c Release -r linux-arm64 --self-contained false`):
  48 MB. It runs with the runtime from `dotnet-runtime-11.0.0-linux-arm64.tar.gz` (35,716,289 bytes
  download, 87 MB extracted), found through `DOTNET_ROOT` in the measurement. The `dotnet` build bundle
  installs that runtime into the image (see below).

## Add a Linux head to an existing MAUI app

With the template:

```sh
dotnet new install OpenMaui.Linux.Templates
dotnet new openmaui-linux-xaml -n MyApp
```

Or add the package to your own project and call `.UseLinux()` in `MauiProgram`:

```sh
dotnet add package OpenMaui.Controls.Linux
```

```csharp
var builder = MauiApp.CreateBuilder();
builder
    .UseMauiApp<App>()
    .UseLinux();
```

The measured template targets `net11.0`.

## Publish

Build for arm64 on your PC (no need to build on the phone):

```sh
# with the `dotnet` bundle in the image: 48 MB in the measured app
dotnet publish -c Release -r linux-arm64 --self-contained false

# without it: the app carries its own runtime, 135 MB in the measured app
dotnet publish -c Release -r linux-arm64 --self-contained
```

To get the shared runtime into the image, build with the optional `dotnet` bundle, for example
`APPS="firefox calls chats contacts calculator clocks editor viewer files dotnet" ./build.sh xiaomi-jasmine`.
It installs the pinned .NET 11.0.0 runtime in `/usr/lib/dotnet`, a `/usr/bin/dotnet` symlink and
`/etc/dotnet/install_location`, so framework-dependent apphosts find the runtime without `DOTNET_ROOT`.
Details and how to bump the pin: [README.md](../README.md#build-options).

## Install on the phone

Copy the publish folder to the phone, for example to `/opt/<app>` (needs sudo) or `~/.local/opt/<app>`,
and make the apphost executable:

```sh
scp -r bin/Release/net11.0/linux-arm64/publish/ phone@172.16.42.1:~/.local/opt/myapp
ssh phone@172.16.42.1 chmod +x ~/.local/opt/myapp/MyApp
```

The apphost is the file named after your assembly. Run it from a terminal on the phone to check that it
starts before you add a launcher entry.

## Add a launcher entry

Put a `.desktop` file in `~/.local/share/applications` (or `/usr/share/applications`) with a name, the
absolute path of the apphost and the absolute path of a PNG icon:

```ini
[Desktop Entry]
Type=Application
Name=My App
Exec=/home/phone/.local/opt/myapp/MyApp
Icon=/home/phone/.local/opt/myapp/icon.png
```

revive-shell reads those folders once, at startup. Until live reload lands, a new entry shows up after
`systemctl restart revive-shell` (with sudo as the `phone` user).

## What is not there yet

- **OpenMaui is a community project**, not part of MAUI and not maintained by revive. Its source is at
  <https://github.com/open-maui/maui-linux>.
- **Essentials coverage**: only the template's controls (label, button, checkbox, entry, slider) were
  tested. We have not measured which MAUI Essentials APIs or other controls work on the phone, so test
  each one your app uses.
- **MAUI as an Android APK through ATL does not work**, measured: with `net11.0-android` (CoreCLR) the
  [Android Translation Layer](ANDROID-APPS.md) loads the Java side and `libmonodroid` / `libcoreclr`
  through bionic_translation, then aborts with `Failed to initialize CoreCLR. Error code: 8007ff14`.
  .NET 11 no longer builds Android apps with Mono (NETSDK1242). Use the OpenMaui route above instead.

## Links

- OpenMaui source: <https://github.com/open-maui/maui-linux>
- Packages: `OpenMaui.Controls.Linux`, `OpenMaui.Linux.Templates`
- .NET 11 release metadata (runtime URLs and hashes): <https://builds.dotnet.microsoft.com/dotnet/release-metadata/11.0/releases.json>
- revive build options, including the `dotnet` bundle: [README.md](../README.md#build-options)
- Android apps on revive: [ANDROID-APPS.md](ANDROID-APPS.md)
