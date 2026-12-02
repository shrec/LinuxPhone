#!/usr/bin/python3
"""revive-android: install an Android APK and run it under android-translation-layer inside bubblewrap.

    revive-android install APK [--grant GROUP[,GROUP...]] [--sdk-int N]
    revive-android run PACKAGE
    revive-android permissions PACKAGE [grant|revoke GROUP]
    revive-android remove PACKAGE

The app only gets what the user granted. Groups: network, camera, microphone, files (`audio` is the old name
of `microphone`). Every app can play sound; only `microphone` lets it record. Location and contacts
permissions are reported but cannot be granted (the sandbox has nothing to give). Python 3 standard
library only. See docs/ANDROID-APPS.md.

This is the program; `revive-android` next to it is a tiny launcher that imports it.
"""
import argparse
import glob
import importlib.util
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
import types
import zipfile
from pathlib import Path

ATL = "android-translation-layer"
SYSTEM_PORT = "/usr/lib/revive/revive_port.py"  # installed under /usr/lib/revive by build.sh
REPO_PORT = Path(__file__).resolve().parent.parent / "revive-port" / "revive-port.py"  # a checkout (tests)

GRANTABLE = ("network", "camera", "microphone", "files")
UNAVAILABLE = ("location", "contacts")  # reported as requested, never grantable
PERMISSION_GROUPS = {
    "INTERNET": "network",
    "CAMERA": "camera",
    "RECORD_AUDIO": "microphone",
    "READ_EXTERNAL_STORAGE": "files",
    "WRITE_EXTERNAL_STORAGE": "files",
    "MANAGE_EXTERNAL_STORAGE": "files",
    "ACCESS_FINE_LOCATION": "location",
    "ACCESS_COARSE_LOCATION": "location",
    "ACCESS_BACKGROUND_LOCATION": "location",
    "READ_CONTACTS": "contacts",
    "WRITE_CONTACTS": "contacts",
}
HOME_FOLDERS = ("Documents", "Downloads", "Music", "Pictures", "Videos")
PACKAGE_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+$")
RESOURCE_REF_RE = re.compile(r"^@0x([0-9a-fA-F]{1,8})$")  # how revive-port prints a reference attribute
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"
MAX_ICON_BYTES = 4 * 1024 * 1024  # a launcher icon is a few KiB; refuse to unpack anything absurd


class ReviveError(Exception):
    """A user-facing error: printed without a traceback, exit status 1."""


# ---------------------------------------------------------------- permissions

def permission_group(permission):
    """'android.permission.CAMERA' -> 'camera'; None when the permission needs no group."""
    prefix = "android.permission."
    if not permission.startswith(prefix):
        return None
    name = permission[len(prefix):]
    if name.startswith("READ_MEDIA_"):
        return "files"
    return PERMISSION_GROUPS.get(name)


def requested_groups(permissions):
    """(grantable groups, unavailable groups) the permission list asks for, each in a fixed order."""
    found = {permission_group(p) for p in permissions}
    return ([g for g in GRANTABLE if g in found], [g for g in UNAVAILABLE if g in found])


def parse_groups(values):
    """['network,camera', 'microphone'] -> ['network', 'camera', 'microphone'] (order kept, no duplicates,
    names checked). `audio` is accepted as an old name for `microphone` (back-compat)."""
    groups = []
    for value in values or []:
        for g in value.split(","):
            g = g.strip().lower()
            if not g:
                continue
            if g == "audio":
                g = "microphone"
            if g not in GRANTABLE + UNAVAILABLE:
                raise ReviveError("unknown group '%s' (groups: %s)" % (g, ", ".join(GRANTABLE)))
            if g not in groups:
                groups.append(g)
    return groups


def config_groups(config):
    """The granted groups stored in an app.json, in GRANTABLE order. An old file may say `audio`: that is
    `microphone` (it is written back as `microphone` the next time the config is saved)."""
    stored = {"microphone" if g == "audio" else g for g in config.get("groups", [])}
    return [g for g in GRANTABLE if g in stored]


def check_grantable(group, requested):
    """Raise unless `group` can be granted to an app whose permissions ask for the `requested` groups."""
    if group in UNAVAILABLE:
        raise ReviveError("'%s' is not available in the sandbox; it cannot be granted" % group)
    if group not in GRANTABLE:
        raise ReviveError("unknown group '%s' (groups: %s)" % (group, ", ".join(GRANTABLE)))
    if group not in requested:
        raise ReviveError("the app does not request '%s'; it cannot be granted" % group)


# ---------------------------------------------------------------- sandbox (pure functions)

def sandbox_env(environ, home, runtime_dir):
    """The only variables the app sees. DBUS_SESSION_BUS_ADDRESS is the proxied socket, never the real bus."""
    env = {
        "HOME": home,
        "PATH": environ.get("PATH") or "/usr/local/bin:/usr/bin:/bin",
        "XDG_RUNTIME_DIR": runtime_dir,
        "WAYLAND_DISPLAY": environ.get("WAYLAND_DISPLAY") or "wayland-0",
        "DBUS_SESSION_BUS_ADDRESS": "unix:path=%s/bus" % runtime_dir,
        # Sound always works (see build_bwrap_argv): point SDL2 (ATL's audio backend) at the
        # bound pulse/native socket, playback-only unless `microphone` was granted.
        "SDL_AUDIODRIVER": "pulseaudio",
        "PULSE_SERVER": "unix:%s/pulse/native" % runtime_dir,
    }
    for key in sorted(environ):
        if key == "LANG" or key.startswith("LC_"):
            env[key] = environ[key]
    for key in ("GSK_RENDERER", "FD_MESA_DEBUG"):  # the Adreno 5xx workarounds of the Mi A2
        if key in environ:
            env[key] = environ[key]
    return env


def build_bwrap_argv(apk, atl_data, cache, home, runtime_dir, proxy_socket, groups, sdk_int=None,
                     environ=None, exists=os.path.exists, glob_fn=glob.glob):
    """The complete bwrap command line. All paths are POSIX strings; `exists` and `glob_fn` look at the host
    and can be replaced, so this runs without bwrap and without a phone."""
    environ = os.environ if environ is None else environ
    groups = {"microphone" if g == "audio" else g for g in groups}  # `audio`: the old name of `microphone`
    env = sandbox_env(environ, home, runtime_dir)
    display = env["WAYLAND_DISPLAY"]
    wayland = display if display.startswith("/") else "%s/%s" % (runtime_dir, display)  # libwayland allows both
    argv = ["bwrap", "--unshare-all"]
    if "network" in groups:
        argv.append("--share-net")
    argv += [
        "--die-with-parent", "--clearenv",
        "--ro-bind", "/usr", "/usr",
        "--symlink", "usr/lib", "/lib", "--symlink", "usr/bin", "/bin", "--symlink", "usr/sbin", "/sbin",
        "--ro-bind", "/etc", "/etc",
        "--proc", "/proc", "--dev", "/dev",
        "--dev-bind", "/dev/dri", "/dev/dri",
        "--ro-bind", "/sys", "/sys",
        "--tmpfs", "/tmp", "--tmpfs", "/home",
        "--dir", home,
        "--bind", atl_data, atl_data,
        "--bind", cache, "%s/.cache" % home,  # per app: ART compiled code is not shared between apps
        "--ro-bind", apk, apk,  # the real path: ATL aborts on a short one like /app/app.apk
        "--dir", runtime_dir,
        "--ro-bind", wayland, wayland,
        "--ro-bind", proxy_socket, "%s/bus" % runtime_dir,  # the filtered proxy, not the real session bus
    ]
    if "camera" in groups:
        for pattern in ("/dev/video*", "/dev/media*"):
            for dev in sorted(glob_fn(pattern)):
                argv += ["--dev-bind", dev, dev]
    # Every sandbox gets sound (Android lets any app play audio); only the
    # `microphone` grant gives the real PulseAudio socket (and thus the mic).
    # pipewire-0 (the native protocol) is never bound: it has no equivalent
    # restriction. See rootfs/etc/{pipewire,wireplumber}/*.conf.d/60-revive-sandbox.conf.
    pulse_native = "%s/pulse/native" % runtime_dir
    if "microphone" in groups:
        if exists(pulse_native):
            argv += ["--ro-bind", pulse_native, pulse_native]
    else:
        playback = "%s/pulse/revive-playback" % runtime_dir
        if exists(playback):
            argv += ["--ro-bind", playback, pulse_native]
    if "files" in groups:
        for folder in HOME_FOLDERS:
            path = "%s/%s" % (home, folder)
            if exists(path):
                argv += ["--bind", path, path]
    for key, value in env.items():
        argv += ["--setenv", key, value]
    argv += [ATL, apk]
    if sdk_int is not None:
        argv += ["--sdk-int", str(sdk_int)]
    return argv


def build_proxy_argv(host_bus_address, proxy_socket):
    """xdg-dbus-proxy: Notifications, and calls to the portal's Settings interface; everything else is dropped."""
    return ["xdg-dbus-proxy", host_bus_address, proxy_socket, "--filter",
            "--talk=org.freedesktop.Notifications",
            "--call=org.freedesktop.portal.Desktop=org.freedesktop.portal.Settings.*"]


# ---------------------------------------------------------------- storage

def home_dir():
    return os.environ.get("HOME") or os.path.expanduser("~")


def validate_package(package):
    if not PACKAGE_RE.match(package or ""):
        raise ReviveError("not a package name: %r" % (package,))
    return package


def app_paths(home, package):
    share = Path(home) / ".local" / "share"
    root = share / "revive-android" / package
    apk = root / (package + ".apk")  # the file name matters: ATL names its data dir after it
    return types.SimpleNamespace(
        root=root, apk=apk, config=root / "app.json", cache=root / "cache", icon=root / "icon.png",
        desktop=share / "applications" / ("revive-android-%s.desktop" % package),
        atl_data=share / "android_translation_layer" / (apk.name + "_"))


def load_config(paths, package):
    try:
        with open(paths.config, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        raise ReviveError("%s is not installed (revive-android install APK)" % package)


def save_config(paths, config):
    with open(paths.config, "w", encoding="utf-8", newline="\n") as f:
        json.dump(config, f, indent=2, sort_keys=True)
        f.write("\n")


def load_port():
    """revive-port's parser, loaded with importlib: the installed copy, else the one in the checkout."""
    for path in (SYSTEM_PORT, str(REPO_PORT)):
        if os.path.isfile(path):
            spec = importlib.util.spec_from_file_location("revive_port", path)
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            return module
    raise ReviveError("revive-port not found (%s)" % SYSTEM_PORT)


def resource_id(value):
    """'@0x7f0a0001' (a reference attribute as revive-port prints it) -> 0x7f0a0001; None for anything else."""
    m = RESOURCE_REF_RE.match(value) if isinstance(value, str) else None
    return int(m.group(1), 16) if m else None


def read_arsc(z):
    """The bytes of resources.arsc, or None when the APK has none (or it cannot be read)."""
    try:
        return z.read("resources.arsc")
    except (KeyError, OSError, RuntimeError, zipfile.BadZipFile, EOFError):
        return None


def read_manifest(apk):
    """(manifest_info, label or None) of an APK. A label that is a resource reference is looked up in resources.arsc."""
    port = load_port()
    try:
        with zipfile.ZipFile(apk) as z:
            root = port.parse_axml(z.read("AndroidManifest.xml"))
            arsc = read_arsc(z)
        info = port.manifest_info(root)
        application = next((c for c in root["children"] if c["tag"] == "application"), {"attrs": {}})
    except Exception as e:  # an untrusted file: a truncated manifest can fail anywhere in the parser
        raise ReviveError("cannot read the manifest of %s: %s" % (apk, e))
    label = application["attrs"].get("label")
    ref = resource_id(label)
    if ref is not None:
        label = port.resolve_string(arsc, ref) if arsc is not None else None
    if not isinstance(label, str) or label.startswith("@") or not label.strip():
        label = None  # no label, or one that could not be resolved: the package name is shown instead
    return info, label


def icon_rank(entry):
    """Sort key of a resolve_files() entry: the higher the density, the better. anydpi is a vector (XML) and
    ranks last; nodpi and an unqualified file count as mdpi."""
    dpi = entry.get("dpi")
    if dpi == 0xFFFE:
        return 0
    if dpi in (None, 0, 0xFFFF):
        return 160
    return dpi


def pick_icon_file(files, names):
    """The path of the best icon in `files` (resolve_files() entries) that is a PNG present in `names`; None if
    there is none. XML (adaptive and vector icons) and WEBP are skipped: only PNG can be used without Pillow."""
    best = None
    for entry in files:
        path = entry.get("path")
        if not isinstance(path, str) or not path.lower().endswith(".png") or path not in names:
            continue
        if best is None or icon_rank(entry) > icon_rank(best):
            best = entry
    return best["path"] if best else None


def read_icon(apk):
    """The PNG bytes of the app's launcher icon (the application element's android:icon), or None."""
    try:
        port = load_port()
        with zipfile.ZipFile(apk) as z:
            application = next((c for c in port.parse_axml(z.read("AndroidManifest.xml"))["children"]
                                if c["tag"] == "application"), {"attrs": {}})
            ref = resource_id(application["attrs"].get("icon"))
            arsc = read_arsc(z)
            if ref is None or arsc is None:
                return None
            path = pick_icon_file(port.resolve_files(arsc, ref), set(z.namelist()))
            if path is None or z.getinfo(path).file_size > MAX_ICON_BYTES:
                return None
            data = z.read(path)
    except Exception:  # an untrusted file, and the icon is optional: no icon is the safe answer
        return None
    return data if data.startswith(PNG_MAGIC) else None


def desktop_entry(package, label, icon=None):
    name = " ".join((label or package).split())
    icon_line = "Icon=%s\n" % icon if icon else ""
    return ("[Desktop Entry]\nType=Application\nName=%s\n%sExec=revive-android run %s\nTerminal=false\n"
            "Categories=Android;\n" % (name, icon_line, package))


# ---------------------------------------------------------------- commands

def out_groups(out, grantable, unavailable, granted):
    out("Requests: %s" % (", ".join(grantable + unavailable) or "nothing that needs a grant"))
    out("Granted: %s" % (", ".join(granted) or "none"))
    if unavailable:
        out("Not available in the sandbox: %s" % ", ".join(unavailable))


def suggest_sdk_int(apk, min_sdk):
    """revive-port's suggested SDK_INT for an APK whose resources exist only above its minSdk, or None.
    Never raises: a failure is a warning on stderr and the old behaviour (no sdk_int)."""
    try:
        port = load_port()
        with zipfile.ZipFile(apk) as z:
            names = z.namelist()
        return port.sdk_resources(names, min_sdk).get("suggested_sdk_int")
    except Exception as e:  # revive-port missing, broken or confused by an odd APK: the install goes on
        sys.stderr.write("warning: cannot choose SDK_INT from the resources (%s); ATL will use the app's minSdk\n" % e)
        return None


def cmd_install(apk, grant=(), sdk_int=None, home=None, out=print):
    home = home or home_dir()
    info, label = read_manifest(apk)
    if sdk_int is None:
        sdk_int = suggest_sdk_int(apk, info["min_sdk"])
        if sdk_int is not None:
            out("SDK_INT %d: some resources exist only for Android %d+ (override with --sdk-int)" % (sdk_int, sdk_int))
    package = validate_package(info["package"])
    grantable, unavailable = requested_groups(info["permissions"])
    groups = parse_groups(grant)
    for g in groups:
        check_grantable(g, grantable)  # refuse before anything is written
    p = app_paths(home, package)
    p.root.mkdir(parents=True, exist_ok=True)
    p.cache.mkdir(exist_ok=True)
    if not (p.apk.exists() and os.path.samefile(apk, p.apk)):
        shutil.copyfile(apk, p.apk)
    icon = None
    png = read_icon(apk)
    if png is not None:
        p.icon.write_bytes(png)
        icon = str(p.icon)
    elif p.icon.exists():
        p.icon.unlink()  # a reinstall without an icon must not keep the old one
    save_config(p, {"package": package, "label": label, "permissions": info["permissions"],
                    "groups": groups, "sdk_int": sdk_int})
    p.desktop.parent.mkdir(parents=True, exist_ok=True)
    # Write a temporary file and rename it over the entry: the launcher watches the folder, and a rename is a
    # folder change it sees (rewriting the file in place is not; measured on the phone), and it never reads
    # a half-written entry.
    tmp = p.desktop.with_name("." + p.desktop.name + ".tmp")
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(desktop_entry(package, label, icon))
    os.replace(tmp, p.desktop)
    out("Installed %s (%s)" % (package, label or "no label"))
    out_groups(out, grantable, unavailable, groups)
    return package


def cmd_permissions(package, action=None, group=None, home=None, out=print):
    validate_package(package)
    p = app_paths(home or home_dir(), package)
    config = load_config(p, package)
    grantable, unavailable = requested_groups(config.get("permissions", []))
    granted = config_groups(config)
    if action:
        if not group:
            raise ReviveError("%s needs a group (%s)" % (action, ", ".join(GRANTABLE)))
        group = group.strip().lower()
        if group == "audio":
            group = "microphone"
        if action == "grant":
            check_grantable(group, grantable)
            if group not in granted:
                granted.append(group)
        else:
            if group not in GRANTABLE + UNAVAILABLE:
                raise ReviveError("unknown group '%s' (groups: %s)" % (group, ", ".join(GRANTABLE)))
            granted = [g for g in granted if g != group]
        granted = [g for g in GRANTABLE if g in granted]
        config["groups"] = granted
        save_config(p, config)
        out("%s %s for %s (takes effect at the next start)"
            % ("Granted" if action == "grant" else "Revoked", group, package))
    out_groups(out, grantable, unavailable, granted)
    return granted


def cmd_remove(package, home=None, out=print):
    validate_package(package)
    p = app_paths(home or home_dir(), package)
    found = False
    for path in (p.root, p.atl_data):  # p.root holds the APK, the cache and the extracted icon.png
        if path.is_dir():
            shutil.rmtree(path)
            found = True
    if p.desktop.exists():
        p.desktop.unlink()
        found = True
    if not found:
        raise ReviveError("%s is not installed" % package)
    out("Removed %s" % package)


def cmd_run(package, environ=None):
    environ = os.environ if environ is None else environ
    validate_package(package)
    home = home_dir()
    p = app_paths(home, package)
    config = load_config(p, package)
    if not p.apk.is_file():
        raise ReviveError("%s is missing; install the app again" % p.apk)
    runtime = environ.get("XDG_RUNTIME_DIR") or "/run/user/%d" % os.getuid()
    p.cache.mkdir(parents=True, exist_ok=True)
    p.atl_data.mkdir(parents=True, exist_ok=True)
    proxy_socket = "%s/revive-android-%s.bus" % (runtime, package)
    host_bus = environ.get("DBUS_SESSION_BUS_ADDRESS") or "unix:path=%s/bus" % runtime
    groups = config_groups(config)
    bwrap = build_bwrap_argv(str(p.apk), str(p.atl_data), str(p.cache), home, runtime, proxy_socket, groups,
                             config.get("sdk_int"), environ)
    if os.path.exists(proxy_socket):
        os.unlink(proxy_socket)
    try:
        proxy = subprocess.Popen(build_proxy_argv(host_bus, proxy_socket))
    except OSError as e:
        raise ReviveError("cannot start xdg-dbus-proxy: %s" % e)
    old = signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    try:
        for _ in range(100):  # the app must not start before the proxy listens
            if os.path.exists(proxy_socket):
                break
            if proxy.poll() is not None:
                raise ReviveError("xdg-dbus-proxy exited with status %s" % proxy.returncode)
            time.sleep(0.05)
        else:
            raise ReviveError("xdg-dbus-proxy did not create %s" % proxy_socket)
        try:
            return subprocess.call(bwrap)
        except OSError as e:
            raise ReviveError("cannot start bwrap: %s" % e)
    finally:
        signal.signal(signal.SIGTERM, old)
        proxy.terminate()
        try:
            proxy.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proxy.kill()
            proxy.wait()
        if os.path.exists(proxy_socket):
            os.unlink(proxy_socket)


# ---------------------------------------------------------------- command line

def main(argv=None):
    ap = argparse.ArgumentParser(prog="revive-android", description="Install and run Android apps in a sandbox.")
    sub = ap.add_subparsers(dest="command", required=True)
    s = sub.add_parser("install", help="install an APK")
    s.add_argument("apk")
    s.add_argument("--grant", action="append", default=[], metavar="GROUP[,GROUP...]",
                   help="groups to grant: %s (only groups the app requests)" % ", ".join(GRANTABLE))
    s.add_argument("--sdk-int", type=int, help="Android SDK_INT for the app (see docs/ANDROID-APPS.md)")
    s = sub.add_parser("run", help="run an installed app in the sandbox")
    s.add_argument("package")
    s = sub.add_parser("permissions", help="show or change grants")
    s.add_argument("package")
    s.add_argument("action", nargs="?", choices=("grant", "revoke"))
    s.add_argument("group", nargs="?")
    s = sub.add_parser("remove", help="remove an app, its launcher entry and its data")
    s.add_argument("package")
    args = ap.parse_args(argv)
    try:
        if args.command == "install":
            if args.sdk_int is not None and args.sdk_int < 1:
                raise ReviveError("--sdk-int must be a positive number")
            cmd_install(args.apk, args.grant, args.sdk_int)
        elif args.command == "run":
            return cmd_run(args.package)
        elif args.command == "permissions":
            cmd_permissions(args.package, args.action, args.group)
        else:
            cmd_remove(args.package)
    except ReviveError as e:
        print("revive-android: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
