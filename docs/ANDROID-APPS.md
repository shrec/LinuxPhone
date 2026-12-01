# Android apps on revive

revive has no Android and no Google services. To let Android apps still run, the optional `android`
build bundle adds the **Android Translation Layer** (ATL): an ART runtime plus a re-implementation of
the Android APIs on top of GTK4. The APK runs as an ordinary Linux process in the revive session,
natively, with no container and no virtual machine. This is not Waydroid and not a full Android: only
the parts of the Android API that ATL implements exist, and nothing from Google ships with it.

This is early. Three apps run (one needs a flag), and the rest of the world is untested.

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
export XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-0 GSK_RENDERER=gl FD_MESA_DEBUG=noblit
# a D-Bus session bus must be reachable too (DBUS_SESSION_BUS_ADDRESS, set in the shell's session)
android-translation-layer app.apk
android-translation-layer app.apk -l org/example/app/MainActivity   # start a named activity
android-translation-layer --install app.apk                         # add a launcher entry
```

- ATL needs a Wayland display, a D-Bus session bus and `XDG_RUNTIME_DIR`, which is why they are set above.
- `GSK_RENDERER=gl FD_MESA_DEBUG=noblit` are the Adreno 5xx workarounds of the Mi A2 that the session
  already gives every app started from the launcher (`devices/xiaomi-jasmine/rootfs/etc/environment.d/90-adreno5xx.conf`).
  From an ssh shell you have to set them yourself. Without `FD_MESA_DEBUG=noblit`, GTK4 draws every
  scaled-down image black: GTK mipmaps it, and the freedreno blitter path breaks that (measured with a
  plain GTK4 test, not only ATL).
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
| `views_widgets_samples_flower_finder.apk` (Kotlin RecyclerView sample, run with `--sdk-int 24`) | works: the "Flower finder" list shows its flower images, and tapping a flower opens its detail page. Its images exist only in `drawable-v24` and ATL sets `SDK_INT` to the app's minSdk, hence `--sdk-int 24`. Without the flag it aborts on `Resources$NotFoundException` (`drawable/rose`); with `--sdk-int 30` it aborts on a missing `WindowInsets.inset(IIII)`. Before the local ATL patch it aborted with `IllegalStateException: Restarter must be created only during owner's initialization stage` |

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

1. Run `revive-port app.apk` first (see [Check an APK with revive-port](#check-an-apk-with-revive-port)),
   then build a normal APK and try it as above. Read the output of `android-translation-layer` in the
   terminal; a Java exception or abort message there is the first clue.
2. Avoid Google Play Services dependencies (or make them optional), and test the lifecycle paths
   (create, rotate, back, resume).
3. Report what you find, with the APK or a minimal sample, to ATL upstream
   ([gitlab.com/android_translation_layer](https://gitlab.com/android_translation_layer/android_translation_layer))
   when it is an ATL bug, or to revive when it is about the image or the build. Build details of ATL
   itself: [upstream Build.md](https://gitlab.com/android_translation_layer/android_translation_layer/-/raw/master/doc/Build.md).

## Check an APK with revive-port

`tools/revive-port/revive-port.py` tells you, before you try an APK, what in it will not work under ATL
and why. It needs only Python 3 (standard library), runs on the phone and on a PC, and only reads the
APK as data: it never executes any code from it.

```sh
python3 tools/revive-port/revive-port.py app.apk
python3 tools/revive-port/revive-port.py app.apk --atl /path/to/api-impl.jar   # another ATL build
python3 tools/revive-port/revive-port.py app.apk --json                        # the same report as JSON
```

`--atl` defaults to ATL's own `api-impl.jar` on the phone
(`/usr/lib/aarch64-linux-gnu/java/dex/android_translation_layer/api-impl.jar`). On a PC copy that file
from a phone or from an ATL build and pass it with `--atl`; without it the report still prints every
section except the API check, which says "not checked".

The report has these sections:

- **Summary**: a verdict, first match wins. `blocked`: the APK has native libraries (`lib/<abi>/`) but
  none for `arm64-v8a`, so they cannot load. `needs-work`: the app uses Google Play Services / Firebase.
  `try-it`: ATL lacks some referenced `android.*` APIs ("N referenced android.* APIs are missing in ATL; the
  app crashes only if it reaches one, androidx guards many behind SDK checks"); Gravity Defied and the
  Compose demo have such references and run. `likely-works`: nothing missing and no Play Services. It is a
  prediction from static facts, not a test: an app can pass and still fail at run time.
- **Try it**: the `android-translation-layer` command line for this APK, with `-l pkg/path/Activity`
  (the manifest's MAIN/LAUNCHER activity) and `--sdk-int N` when the SDK level section suggests one.
  Set the environment from [Try an APK](#try-an-apk) first.
- **Missing ATL APIs**: the `android.*` methods and classes in the app's dex files (every `classes*.dex`)
  that ATL's `api-impl.jar` does not define, grouped by class, the top 30 classes with their counts
  (`--json` lists all). A method counts as defined when ATL defines it on the class or on a superclass or
  interface, so `TextView.setAlpha` is fine when ATL defines `View.setAlpha`. Constructors (`<init>`) are
  not inherited and must be defined on the exact class. Calls through the app's own subclasses
  (`MainActivity.setContentView`) are followed up the app's class hierarchy; a method no app class defines
  is checked against, and reported under, the `android.*` ancestor it resolves to (`android.app.Activity`).
  Not checked: `android.system.*` and `android.icu.*` (ART's core libraries provide them, ATL's jar may
  not), and methods inherited from `java.*` classes (listed as "could not be verified"). Names and
  descriptors are compared, not behavior: a method ATL defines can still be a stub. A reference is not a
  call: androidx guards many of these behind `SDK_INT` checks, and the app only crashes if it reaches one.
- **Play Services**: any type from `com.google.android.gms` or `com.google.firebase`. These do not exist
  on revive.
- **SDK level**: ATL sets `SDK_INT` to the app's minSdk. If some of the app's resources exist only under a
  version qualifier above minSdk (for example `drawable-v24` only, minSdk 21), the app cannot find them, and
  the report suggests `--sdk-int` with the highest of those versions, no higher. A higher `--sdk-int` can
  expose newer missing APIs (androidx takes newer code paths), so use the lowest value that works: the
  flower finder aborts on a missing API with `--sdk-int 30` and runs with 24. Resources of well-known
  libraries (names starting `abc_`, `m3_`, `mtrl_`, `material_`, `design_`, `notification_`, `compat_`,
  `tooltip_`, `androidx_`, `btn_checkbox_`, `btn_radio_`, `exo_`, `common_google_`) are listed separately
  ("usually guarded by SDK checks, not used for the suggestion"): Material3's `color-v31/m3_dynamic_*` only
  matter on SDK 31+ code paths. This is read from the `res/` directory names in the APK, not from
  `resources.arsc`, and obfuscated resource paths hide it; the report says so.
- **Permissions**: the permissions the manifest requests.
- **Native code**: the ABIs under `lib/`, and whether `arm64-v8a` is there.

Tests: `cd tools/revive-port && python3 -m unittest`.
