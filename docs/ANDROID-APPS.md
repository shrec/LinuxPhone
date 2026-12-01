# Android apps on revive

revive has no Android and no Google services. To let Android apps still run, the optional `android`
build bundle adds the **Android Translation Layer** (ATL): an ART runtime plus a re-implementation of
the Android APIs on top of GTK4. The APK runs as an ordinary Linux process in the revive session,
natively, with no container and no virtual machine. This is not Waydroid and not a full Android: only
the parts of the Android API that ATL implements exist, and nothing from Google ships with it.

This is early. Two apps run well, one starts with a flag but renders its images as black squares, and the rest of the world is untested.

## Get it

`android` is not in the default `APPS`. It adds about 190 MB (compressed) to the build, and the first
build takes several hours because ATL has to be compiled natively for arm64 (under qemu on a PC).
Details and the cache: [README, Build options](../README.md#build-options).

```sh
APPS="firefox calls chats contacts calculator clocks editor viewer files android" ./build.sh xiaomi-jasmine
```

The build compiles ATL with `tools/atl/`, pinned to exact upstream commits (`out/atl/versions.txt`
lists what was built), then installs the result and the Debian libraries it needs into the image.
revive also applies local ATL patches from `tools/atl/patches` until they are upstream (listed as
`patch <name>@<hash>` in `versions.txt`). The one there now,
`0001-FragmentTransaction-move-added-fragments-only-as-far`, fixes the fragment lifecycle and with it
the androidx "Restarter must be created only during owner's initialization stage" abort.

## Try an APK

Copy the APK to the phone (`scp app.apk phone@172.16.42.1:`) and, in a session on the phone with the
shell running:

```sh
export XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-0 GSK_RENDERER=gl
# a D-Bus session bus must be reachable too (DBUS_SESSION_BUS_ADDRESS, set in the shell's session)
android-translation-layer app.apk
android-translation-layer app.apk -l org/example/app/MainActivity   # start a named activity
android-translation-layer --install app.apk                         # add a launcher entry
```

- ATL needs a Wayland display, a D-Bus session bus and `XDG_RUNTIME_DIR`, which is why they are set above.
- `GSK_RENDERER=gl` is the workaround for the Adreno 5xx GPU in the Mi A2 (the same one revive uses for
  other GTK4 apps).
- `-l` names the activity to start. Gravity Defied was started with it; the Compose demo was started
  without it and ran.
- `--sdk-int N` sets the Android `SDK_INT` the app sees. By default ATL uses the app's minSdk, which
  decides which resource directories (`drawable-v24`, ...) and which code paths are used. The flower
  finder needs `--sdk-int 24`; with `--sdk-int 30` it aborts on a missing `WindowInsets.inset(IIII)`.
- The first start of an APK took about 45-70 seconds in the tests (dex2oat compiles the app's code).
- The app gets a GTK window with a header bar that has back and close buttons.

## What was tested

Measured on the Xiaomi Mi A2 with APKs from the
[ATL test APK collection](https://gitlab.com/android_translation_layer/atl_test_apks):

| APK | Result |
|---|---|
| `org.happysanta.gd_29.apk` (Gravity Defied, a game; started with `-l org/happysanta/gd/GDActivity`) | works: splash screen, main menu, menus react to touch |
| `compose_demo_app.apk` (Jetpack Compose demo, started without `-l`) | works: the UI renders |
| `views_widgets_samples_flower_finder.apk` (Kotlin RecyclerView sample, run with `--sdk-int 24`) | starts and shows its "Flower finder" list; the list's images render as black squares (not investigated). Its images exist only in `drawable-v24` and ATL sets `SDK_INT` to the app's minSdk, hence `--sdk-int 24`. Without the flag it aborts on `Resources$NotFoundException` (`drawable/rose`); with `--sdk-int 30` it aborts on a missing `WindowInsets.inset(IIII)`. Before the local ATL patch it aborted with `IllegalStateException: Restarter must be created only during owner's initialization stage` |

Three APKs are not a compatibility statement. "Works" above means a short test: Gravity Defied showed its
menus and took touch input, the Compose demo drew its UI. Not every feature of either app was checked.

## What does not work yet

- **Google Play Services** (Maps, push messages, sign-in, Play billing, and anything that depends on
  them) is not part of this build. Apps that need it will fail or run with those features missing.
- **Missing Android APIs and resource handling.** With `--sdk-int 30` the flower finder aborts on a
  missing `WindowInsets.inset(IIII)`, and its images exist only in `drawable-v24`, so it needs
  `--sdk-int 24`. Other androidx or Jetpack-based apps may hit similar lifecycle or API problems; the
  Compose demo did not.
- Everything not listed in the table is untested: camera, sensors, notifications, background services,
  audio, video, Bluetooth, telephony, and apps with native (NDK) libraries.
- It is a single phone model so far. The runtime is arm64 only, and the build assumes the Debian forky
  arm64 image revive uses.

## For app developers

If you build an Android app and want it to run here:

1. Build a normal APK and try it as above. Read the output of `android-translation-layer` in the
   terminal; a Java exception or abort message there is the first clue.
2. Avoid Google Play Services dependencies (or make them optional), and test the lifecycle paths
   (create, rotate, back, resume).
3. Report what you find, with the APK or a minimal sample, to ATL upstream
   ([gitlab.com/android_translation_layer](https://gitlab.com/android_translation_layer/android_translation_layer))
   when it is an ATL bug, or to revive when it is about the image or the build. Build details of ATL
   itself: [upstream Build.md](https://gitlab.com/android_translation_layer/android_translation_layer/-/raw/master/doc/Build.md).

A compatibility checker, `revive-port`, is planned: you would give it an APK and it would report
which APIs, libraries and permissions the app uses and which of them ATL is known to lack. It does
not exist yet.
