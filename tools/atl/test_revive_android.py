"""Tests for revive-android: no bwrap and no phone needed; a temp HOME and a synthetic APK are used.

    python tools/atl/test_revive_android.py
"""
import contextlib
import importlib.machinery
import importlib.util
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent


def _load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


ra = _load("revive_android", HERE / "revive_android.py")
rp_tests = _load("revive_port_tests", HERE.parent / "revive-port" / "test_revive_port.py")  # its axml and arsc builders

HOME = "/home/phone"
RUN = "/run/user/1000"
APK = HOME + "/.local/share/revive-android/com.example.app/com.example.app.apk"
DATA = HOME + "/.local/share/android_translation_layer/com.example.app.apk_"
CACHE = HOME + "/.local/share/revive-android/com.example.app/cache"
PROXY = RUN + "/revive-android-com.example.app.bus"
REAL_BUS = "unix:path=/run/user/1000/bus,guid=abc"
HOST_ENV = {"PATH": "/usr/bin:/bin", "WAYLAND_DISPLAY": "wayland-1", "LANG": "ka_GE.UTF-8", "LC_ALL": "C",
            "DBUS_SESSION_BUS_ADDRESS": REAL_BUS, "SSH_AUTH_SOCK": "/tmp/agent", "SECRET_TOKEN": "x",
            "HOME": "/elsewhere"}
EXISTING = {HOME + "/Documents", HOME + "/Pictures", RUN + "/pipewire-0", RUN + "/pulse/native"}
DEVICES = {"/dev/video*": ["/dev/video1", "/dev/video0"], "/dev/media*": ["/dev/media0"]}


def argv_for(groups=(), sdk_int=None, environ=HOST_ENV, existing=EXISTING):
    return ra.build_bwrap_argv(APK, DATA, CACHE, HOME, RUN, PROXY, groups, sdk_int, environ,
                               exists=lambda p: p in existing, glob_fn=lambda pat: DEVICES.get(pat, []))


def has_seq(argv, *seq):
    n = len(seq)
    return any(tuple(argv[i:i + n]) == seq for i in range(len(argv) - n + 1))


def setenvs(argv):
    return {argv[i + 1]: argv[i + 2] for i in range(len(argv)) if argv[i] == "--setenv"}


def manifest_tree(package="com.example.app", permissions=("INTERNET", "CAMERA", "READ_CONTACTS",
                                                          "ACCESS_FINE_LOCATION"), label="Example App", icon=None):
    main_filter = ("intent-filter", {}, [("action", {"android:name": "android.intent.action.MAIN"}, []),
                                         ("category", {"android:name": "android.intent.category.LAUNCHER"}, [])])
    app_attrs = {"android:label": label} if label else {}
    if icon is not None:
        app_attrs["android:icon"] = icon
    return ("manifest", {"package": package}, [
        ("uses-sdk", {"android:minSdkVersion": 21, "android:targetSdkVersion": 33}, []),
        *[("uses-permission", {"android:name": "android.permission." + p}, []) for p in permissions],
        ("application", app_attrs, [("activity", {"android:name": ".Main"}, [main_filter])]),
    ])


def write_apk(directory, tree=None, name="app.apk", files=None):
    """An APK with a binary manifest and the extra zip entries in `files` ({name: bytes})."""
    path = Path(directory) / name
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("AndroidManifest.xml", rp_tests.build_axml(tree or manifest_tree()))
        for entry, data in (files or {}).items():
            z.writestr(entry, data)
    return str(path)


class SandboxArgvTests(unittest.TestCase):
    def test_network_only_with_the_grant(self):
        self.assertNotIn("--share-net", argv_for(["camera", "microphone", "files"]))
        self.assertIn("--share-net", argv_for(["network"]))
        self.assertLess(argv_for(["network"]).index("--unshare-all"), argv_for(["network"]).index("--share-net"))

    def test_always_isolated(self):
        argv = argv_for()
        for flag in ("--unshare-all", "--die-with-parent", "--clearenv"):
            self.assertIn(flag, argv)
        self.assertLess(argv.index("--clearenv"), argv.index("--setenv"))
        self.assertTrue(has_seq(argv, "--ro-bind", "/usr", "/usr"))
        self.assertTrue(has_seq(argv, "--ro-bind", "/etc", "/etc"))
        self.assertTrue(has_seq(argv, "--symlink", "usr/lib", "/lib"))
        self.assertTrue(has_seq(argv, "--symlink", "usr/bin", "/bin"))
        self.assertTrue(has_seq(argv, "--symlink", "usr/sbin", "/sbin"))
        self.assertTrue(has_seq(argv, "--proc", "/proc"))
        self.assertTrue(has_seq(argv, "--dev", "/dev"))
        self.assertTrue(has_seq(argv, "--dev-bind", "/dev/dri", "/dev/dri"))
        self.assertTrue(has_seq(argv, "--ro-bind", "/sys", "/sys"))
        self.assertTrue(has_seq(argv, "--tmpfs", "/tmp"))
        self.assertTrue(has_seq(argv, "--tmpfs", "/home"))
        self.assertTrue(has_seq(argv, "--bind", DATA, DATA))
        self.assertTrue(has_seq(argv, "--ro-bind", RUN + "/wayland-1", RUN + "/wayland-1"))

    def test_camera_devices_only_with_the_grant(self):
        without = argv_for(["network", "microphone", "files"])
        for dev in ("/dev/video0", "/dev/video1", "/dev/media0"):
            self.assertNotIn(dev, without)
        granted = argv_for(["camera"])
        for dev in ("/dev/video0", "/dev/video1", "/dev/media0"):
            self.assertTrue(has_seq(granted, "--dev-bind", dev, dev))

    def test_sound_always_bound_as_playback_only_unless_microphone_granted(self):
        without = argv_for(["network", "camera", "files"], existing=EXISTING | {RUN + "/pulse/revive-playback"})
        self.assertNotIn(RUN + "/pipewire-0", without)
        self.assertFalse(has_seq(without, "--ro-bind", RUN + "/pulse/native", RUN + "/pulse/native"))
        self.assertTrue(has_seq(without, "--ro-bind", RUN + "/pulse/revive-playback", RUN + "/pulse/native"))
        granted = argv_for(["microphone"])
        self.assertNotIn(RUN + "/pipewire-0", granted)
        self.assertTrue(has_seq(granted, "--ro-bind", RUN + "/pulse/native", RUN + "/pulse/native"))
        no_sockets = argv_for(["microphone"], existing=set())
        self.assertNotIn(RUN + "/pulse/native", no_sockets)

    def test_sdl_and_pulse_env_always_set(self):
        env = setenvs(argv_for())
        self.assertEqual(env["SDL_AUDIODRIVER"], "pulseaudio")
        self.assertEqual(env["PULSE_SERVER"], "unix:" + RUN + "/pulse/native")

    def test_home_folders_only_with_files(self):
        without = argv_for(["network", "camera", "microphone"])
        for folder in ("Documents", "Pictures"):
            self.assertNotIn(HOME + "/" + folder, without)
        granted = argv_for(["files"])
        self.assertTrue(has_seq(granted, "--bind", HOME + "/Documents", HOME + "/Documents"))
        self.assertTrue(has_seq(granted, "--bind", HOME + "/Pictures", HOME + "/Pictures"))
        self.assertNotIn(HOME + "/Music", granted)  # does not exist on the host

    def test_real_session_bus_is_never_bound(self):
        argv = argv_for(["network", "camera", "microphone", "files"])
        self.assertTrue(has_seq(argv, "--ro-bind", PROXY, RUN + "/bus"))
        binds = [argv[i + 1] for i in range(len(argv)) if argv[i] in ("--ro-bind", "--bind", "--dev-bind")]
        self.assertNotIn(RUN + "/bus", binds)  # as a source: only the proxy socket is
        self.assertNotIn(REAL_BUS, argv)
        self.assertNotIn("/run/user/1000/bus,guid=abc", " ".join(argv))
        self.assertEqual(setenvs(argv)["DBUS_SESSION_BUS_ADDRESS"], "unix:path=" + RUN + "/bus")

    def test_clearenv_and_only_the_listed_variables(self):
        env = setenvs(argv_for(["network"]))
        self.assertEqual(env, {
            "HOME": HOME, "PATH": "/usr/bin:/bin", "XDG_RUNTIME_DIR": RUN, "WAYLAND_DISPLAY": "wayland-1",
            "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + RUN + "/bus", "LANG": "ka_GE.UTF-8", "LC_ALL": "C",
            "SDL_AUDIODRIVER": "pulseaudio", "PULSE_SERVER": "unix:" + RUN + "/pulse/native"})
        argv = argv_for(["network"])
        self.assertNotIn("SSH_AUTH_SOCK", argv)
        self.assertNotIn("SECRET_TOKEN", argv)

    def test_gpu_workarounds_only_when_set(self):
        self.assertNotIn("GSK_RENDERER", setenvs(argv_for()))
        self.assertNotIn("FD_MESA_DEBUG", setenvs(argv_for()))
        env = setenvs(argv_for(environ=dict(HOST_ENV, GSK_RENDERER="gl", FD_MESA_DEBUG="noblit")))
        self.assertEqual((env["GSK_RENDERER"], env["FD_MESA_DEBUG"]), ("gl", "noblit"))

    def test_apk_is_bound_at_its_real_path_and_started(self):
        argv = argv_for()
        self.assertTrue(has_seq(argv, "--ro-bind", APK, APK))
        self.assertEqual(argv[-2:], ["android-translation-layer", APK])
        self.assertEqual(argv_for(sdk_int=24)[-4:], ["android-translation-layer", APK, "--sdk-int", "24"])

    def test_cache_is_bound_at_home_cache(self):
        self.assertTrue(has_seq(argv_for(), "--bind", CACHE, HOME + "/.cache"))

    def test_proxy_filter(self):
        argv = ra.build_proxy_argv(REAL_BUS, PROXY)
        self.assertEqual(argv[:4], ["xdg-dbus-proxy", REAL_BUS, PROXY, "--filter"])
        self.assertEqual(sorted(argv[4:]), [
            "--call=org.freedesktop.portal.Desktop=org.freedesktop.portal.Settings.*",
            "--talk=org.freedesktop.Notifications"])


class PermissionTests(unittest.TestCase):
    def test_android_permission_to_group(self):
        group = ra.permission_group
        self.assertEqual(group("android.permission.INTERNET"), "network")
        self.assertEqual(group("android.permission.CAMERA"), "camera")
        self.assertEqual(group("android.permission.RECORD_AUDIO"), "microphone")
        for p in ("READ_EXTERNAL_STORAGE", "WRITE_EXTERNAL_STORAGE", "MANAGE_EXTERNAL_STORAGE",
                  "READ_MEDIA_IMAGES", "READ_MEDIA_VIDEO", "READ_MEDIA_AUDIO"):
            self.assertEqual(group("android.permission." + p), "files", p)
        self.assertEqual(group("android.permission.ACCESS_FINE_LOCATION"), "location")
        self.assertEqual(group("android.permission.ACCESS_COARSE_LOCATION"), "location")
        self.assertEqual(group("android.permission.READ_CONTACTS"), "contacts")
        self.assertIsNone(group("android.permission.VIBRATE"))
        self.assertIsNone(group("com.example.permission.INTERNET"))

    def test_location_and_contacts_are_reported_not_grantable(self):
        perms = ["android.permission.INTERNET", "android.permission.READ_CONTACTS",
                 "android.permission.ACCESS_FINE_LOCATION", "android.permission.VIBRATE"]
        self.assertEqual(ra.requested_groups(perms), (["network"], ["location", "contacts"]))
        for g in ("location", "contacts"):
            with self.assertRaises(ra.ReviveError):
                ra.check_grantable(g, ["network"])

    def test_parse_groups(self):
        self.assertEqual(ra.parse_groups(["network,camera", "microphone", "network"]),
                         ["network", "camera", "microphone"])
        self.assertEqual(ra.parse_groups(["network,camera", "audio", "network"]),  # old name of `microphone`
                         ["network", "camera", "microphone"])
        self.assertEqual(ra.parse_groups(["audio,microphone"]), ["microphone"])
        with self.assertRaises(ra.ReviveError):
            ra.parse_groups(["sms"])


class InstallTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name
        self.home = str(Path(self.tmp) / "home")
        os.makedirs(self.home)
        self.apk = write_apk(self.tmp)
        self.lines = []
        self.paths = ra.app_paths(self.home, "com.example.app")

    def install(self, grant=(), sdk_int=None, apk=None):
        return ra.cmd_install(apk or self.apk, grant, sdk_int, home=self.home, out=self.lines.append)

    def config(self):
        return json.loads(self.paths.config.read_text(encoding="utf-8"))

    def test_install_copies_the_apk_under_its_package_name(self):
        self.assertEqual(self.install(["network"], 24), "com.example.app")
        self.assertEqual(self.paths.apk.name, "com.example.app.apk")
        self.assertEqual(self.paths.apk.read_bytes(), Path(self.apk).read_bytes())
        self.assertEqual(self.paths.atl_data.name, "com.example.app.apk_")
        self.assertEqual((self.config()["groups"], self.config()["sdk_int"]), (["network"], 24))

    def test_install_writes_the_desktop_entry(self):
        self.install()
        text = self.paths.desktop.read_text(encoding="utf-8")
        self.assertEqual(self.paths.desktop.name, "revive-android-com.example.app.desktop")
        self.assertIn("Exec=revive-android run com.example.app\n", text)
        self.assertIn("Name=Example App\n", text)
        self.assertIn("Type=Application\n", text)

    def test_desktop_name_falls_back_to_the_package(self):
        self.install(apk=write_apk(self.tmp, manifest_tree(label=None), "nolabel.apk"))
        self.assertIn("Name=com.example.app\n", self.paths.desktop.read_text(encoding="utf-8"))

    def test_install_reports_requested_and_granted_groups(self):
        self.install(["network", "camera"])
        report = "\n".join(self.lines)
        self.assertIn("Requests: network, camera, location, contacts", report)
        self.assertIn("Granted: network, camera", report)
        self.assertIn("Not available in the sandbox: location, contacts", report)

    def test_grant_for_a_group_the_app_does_not_request_is_refused(self):
        with self.assertRaises(ra.ReviveError):
            self.install(["network", "audio"])  # RECORD_AUDIO is not in the manifest
        with self.assertRaises(ra.ReviveError):
            self.install(["location"])
        self.assertFalse(self.paths.root.exists())  # nothing was written
        self.assertFalse(self.paths.desktop.exists())

    def test_install_through_main(self):
        with mock.patch.dict(os.environ, {"HOME": self.home, "USERPROFILE": self.home}):
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(ra.main(["install", self.apk, "--grant", "network,camera", "--sdk-int", "24"]), 0)
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(ra.main(["install", self.apk, "--grant", "audio"]), 1)
        self.assertEqual(self.config()["groups"], ["network", "camera"])  # the refused install changed nothing

    def test_grant_and_revoke_round_trip(self):
        self.install(["network"])
        self.assertEqual(ra.cmd_permissions("com.example.app", home=self.home, out=self.lines.append), ["network"])
        self.assertEqual(ra.cmd_permissions("com.example.app", "grant", "camera", home=self.home,
                                            out=self.lines.append), ["network", "camera"])
        self.assertEqual(self.config()["groups"], ["network", "camera"])
        self.assertEqual(ra.cmd_permissions("com.example.app", "revoke", "network", home=self.home,
                                            out=self.lines.append), ["camera"])
        self.assertEqual(self.config()["groups"], ["camera"])
        ra.cmd_permissions("com.example.app", "revoke", "camera", home=self.home, out=self.lines.append)
        self.assertEqual(self.config()["groups"], [])
        self.assertEqual(self.paths.apk.read_bytes(), Path(self.apk).read_bytes())

    def test_grant_refuses_unrequested_and_unavailable_groups(self):
        self.install()
        for group in ("audio", "files", "location", "contacts", "nonsense"):
            with self.assertRaises(ra.ReviveError, msg=group):
                ra.cmd_permissions("com.example.app", "grant", group, home=self.home, out=self.lines.append)
        self.assertEqual(self.config()["groups"], [])

    def mic_apk(self):
        return write_apk(self.tmp, manifest_tree(permissions=("INTERNET", "RECORD_AUDIO")), "mic.apk")

    def test_record_audio_is_the_microphone_group(self):
        self.install(apk=self.mic_apk())
        self.assertIn("Requests: network, microphone", "\n".join(self.lines))
        self.assertEqual(ra.cmd_permissions("com.example.app", "grant", "microphone", home=self.home,
                                            out=self.lines.append), ["microphone"])
        self.assertEqual(self.config()["groups"], ["microphone"])

    def test_audio_alias_in_grant_arguments_means_microphone(self):
        self.install(["network", "audio"], apk=self.mic_apk())
        self.assertEqual(self.config()["groups"], ["network", "microphone"])
        ra.cmd_permissions("com.example.app", "revoke", "audio", home=self.home, out=self.lines.append)
        self.assertEqual(self.config()["groups"], ["network"])
        self.assertEqual(ra.cmd_permissions("com.example.app", "grant", "audio", home=self.home,
                                            out=self.lines.append), ["network", "microphone"])
        self.assertEqual(self.config()["groups"], ["network", "microphone"])

    def test_old_app_json_with_audio_is_read_as_microphone_and_rewritten(self):
        self.install(apk=self.mic_apk())
        config = self.config()
        config["groups"] = ["network", "audio"]
        ra.save_config(self.paths, config)
        self.lines.clear()
        self.assertEqual(ra.cmd_permissions("com.example.app", home=self.home, out=self.lines.append),
                         ["network", "microphone"])
        report = "\n".join(self.lines)
        self.assertIn("Granted: network, microphone", report)
        self.assertNotIn("audio", report)
        ra.cmd_permissions("com.example.app", "grant", "network", home=self.home, out=self.lines.append)
        self.assertEqual(self.config()["groups"], ["network", "microphone"])  # written back as `microphone`
        self.assertEqual(ra.config_groups({"groups": ["audio", "files"]}), ["microphone", "files"])

    def test_permissions_of_an_unknown_package(self):
        with self.assertRaises(ra.ReviveError):
            ra.cmd_permissions("com.example.none", home=self.home, out=self.lines.append)

    def test_remove_deletes_app_desktop_file_and_atl_data(self):
        self.install()
        self.paths.atl_data.mkdir(parents=True)
        (self.paths.atl_data / "state").write_text("x")
        other = ra.app_paths(self.home, "com.example.other")
        other.atl_data.mkdir(parents=True)
        ra.cmd_remove("com.example.app", home=self.home, out=self.lines.append)
        self.assertFalse(self.paths.root.exists())
        self.assertFalse(self.paths.desktop.exists())
        self.assertFalse(self.paths.atl_data.exists())
        self.assertTrue(other.atl_data.exists())
        with self.assertRaises(ra.ReviveError):
            ra.cmd_remove("com.example.app", home=self.home, out=self.lines.append)

    def test_package_names_are_validated(self):
        for bad in ("../x", "a/b.c", "nodots", "", "com.example.app; rm"):
            with self.assertRaises(ra.ReviveError, msg=bad):
                ra.cmd_remove(bad, home=self.home, out=self.lines.append)

    def test_not_an_apk(self):
        junk = Path(self.tmp) / "junk.apk"
        junk.write_bytes(b"not a zip")
        with self.assertRaises(ra.ReviveError):
            self.install(apk=str(junk))

    def v24_apk(self):
        return write_apk(self.tmp, name="v24.apk", files={"res/drawable-v24/rose.png": b"x"})  # minSdk is 21

    def test_sdk_int_is_chosen_from_the_resources(self):
        self.install(apk=self.v24_apk())
        self.assertEqual(self.config()["sdk_int"], 24)
        self.assertIn("SDK_INT 24: some resources exist only for Android 24+ (override with --sdk-int)", self.lines)

    def test_explicit_sdk_int_wins_over_the_suggestion(self):
        self.install(sdk_int=30, apk=self.v24_apk())
        self.assertEqual(self.config()["sdk_int"], 30)
        self.assertFalse(any(line.startswith("SDK_INT") for line in self.lines))

    def test_no_suggestion_leaves_sdk_int_unset(self):
        self.install()
        self.assertIsNone(self.config()["sdk_int"])
        self.assertFalse(any(line.startswith("SDK_INT") for line in self.lines))

    def test_revive_port_failure_does_not_fail_the_install(self):
        with mock.patch.object(ra, "load_port", side_effect=[ra.load_port(), ra.ReviveError("no revive-port")]):
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(self.install(apk=self.v24_apk()), "com.example.app")
        self.assertIsNone(self.config()["sdk_int"])
        self.assertIn("warning", err.getvalue())

    def test_a_failing_suggestion_does_not_fail_the_install(self):
        port = mock.Mock(sdk_resources=mock.Mock(side_effect=RuntimeError("boom")))
        port.parse_axml = ra.load_port().parse_axml
        port.manifest_info = ra.load_port().manifest_info
        port.resolve_string = ra.load_port().resolve_string
        with mock.patch.object(ra, "load_port", return_value=port):
            with contextlib.redirect_stderr(io.StringIO()):
                self.install(apk=self.v24_apk())
        self.assertIsNone(self.config()["sdk_int"])


class ManifestParserTests(unittest.TestCase):
    def test_the_parser_comes_from_revive_port(self):
        port = ra.load_port()
        self.assertTrue(callable(port.parse_axml) and callable(port.manifest_info))
        self.assertNotIn("def parse_axml", (HERE / "revive_android.py").read_text(encoding="utf-8"))


class LauncherTests(unittest.TestCase):
    def run_launcher(self, launcher):
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        return subprocess.run([sys.executable, str(launcher), "--help"], capture_output=True, text=True,
                              env=env, timeout=60)

    def test_the_launcher_runs_help_as_a_subprocess(self):
        done = self.run_launcher(HERE / "revive-android")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("revive-android", done.stdout)
        for command in ("install", "run", "permissions", "remove"):
            self.assertIn(command, done.stdout)

    def test_the_launcher_works_through_a_symlink(self):
        with tempfile.TemporaryDirectory() as tmp:
            link = Path(tmp) / "revive-android"
            try:
                os.symlink(HERE / "revive-android", link)
            except (OSError, NotImplementedError) as e:  # Windows without the symlink privilege
                self.skipTest("cannot create a symlink: %s" % e)
            done = self.run_launcher(link)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("install", done.stdout)

    def test_the_launcher_is_tiny_and_imports_the_module(self):
        text = (HERE / "revive-android").read_text(encoding="utf-8")
        self.assertLess(len(text.splitlines()), 20)
        self.assertIn("import revive_android", text)
        self.assertIn("sys.exit(revive_android.main())", text)


LABEL_ID, ICON_ID = 0x7F010000, 0x7F020000
PNG = b"\x89PNG\r\n\x1a\n"
ICON_FILES = {  # density -> (path in the APK, content)
    160: ("res/mipmap-mdpi/ic_launcher.png", PNG + b"mdpi"),
    320: ("res/mipmap-xhdpi/ic_launcher.png", PNG + b"xhdpi"),
    480: ("res/mipmap-xxhdpi/ic_launcher.webp", b"RIFFxxxxWEBP"),
    640: ("res/mipmap-xxxhdpi/ic_launcher.xml", b"<xml/>"),
    0xFFFE: ("res/mipmap-anydpi-v26/ic_launcher.xml", b"<xml/>"),
}


def app_arsc(label="Real Name", icon_densities=tuple(ICON_FILES)):
    return rp_tests.build_arsc([
        ("string", [("app_name", [(None, ("string", label))])]),  # 0x7f010000
        ("mipmap", [("ic_launcher", [({"density": d}, ("file", ICON_FILES[d][0])) for d in icon_densities])]),  # 0x7f020000
    ])


class LabelAndIconTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = tmp.name
        self.home = str(Path(self.tmp) / "home")
        os.makedirs(self.home)
        self.paths = ra.app_paths(self.home, "com.example.app")
        self.lines = []

    def install(self, label=rp_tests.Ref(LABEL_ID), icon=rp_tests.Ref(ICON_ID), arsc=None, densities=tuple(ICON_FILES),
                zipped=None):
        files = {ICON_FILES[d][0]: ICON_FILES[d][1] for d in densities}
        if arsc is not False:
            files["resources.arsc"] = arsc or app_arsc(icon_densities=densities)
        files.update(zipped or {})
        apk = write_apk(self.tmp, manifest_tree(label=label, icon=icon), files=files)
        return ra.cmd_install(apk, home=self.home, out=self.lines.append)

    def desktop(self):
        return self.paths.desktop.read_text(encoding="utf-8")

    def test_the_label_is_resolved_through_resources_arsc(self):
        self.install()
        self.assertIn("Name=Real Name\n", self.desktop())
        self.assertEqual(json.loads(self.paths.config.read_text(encoding="utf-8"))["label"], "Real Name")
        self.assertIn("Installed com.example.app (Real Name)", self.lines)

    def test_an_unresolvable_label_falls_back_to_the_package(self):
        self.install(arsc=False)  # no resources.arsc at all
        self.assertIn("Name=com.example.app\n", self.desktop())
        self.install(label=rp_tests.Ref(0x7F0100FF))  # not in the table
        self.assertIn("Name=com.example.app\n", self.desktop())
        self.install(arsc=b"not a resource table")
        self.assertIn("Name=com.example.app\n", self.desktop())
        self.assertIn("Installed com.example.app (no label)", self.lines)

    def test_a_literal_label_still_wins_without_resources(self):
        self.install(label="Literal", arsc=False)
        self.assertIn("Name=Literal\n", self.desktop())

    def test_icon_choice_is_the_highest_density_png(self):
        files = [{"path": p, "dpi": d} for d, (p, _) in ICON_FILES.items()]
        names = {p for p, _ in ICON_FILES.values()}
        # xxhdpi is WEBP, xxxhdpi and anydpi are XML: the highest PNG is xhdpi
        self.assertEqual(ra.pick_icon_file(files, names), "res/mipmap-xhdpi/ic_launcher.png")
        self.assertEqual(ra.pick_icon_file(files[:1] + files[2:], names), "res/mipmap-mdpi/ic_launcher.png")
        self.assertIsNone(ra.pick_icon_file(files[2:], names))
        self.assertIsNone(ra.pick_icon_file(files, set()))  # a PNG the APK does not contain
        png = lambda path, dpi: {"path": path, "dpi": dpi}  # noqa: E731
        order = [png("a.png", 0xFFFE), png("b.png", 160), png("c.PNG", 480), png("d.png", 240), png("e.png", 0xFFFF)]
        self.assertEqual(ra.pick_icon_file(order, {"a.png", "b.png", "c.PNG", "d.png", "e.png"}), "c.PNG")
        self.assertEqual(ra.pick_icon_file(order[:2] + order[4:], {"a.png", "b.png", "e.png"}), "b.png")  # first of equals
        self.assertEqual(ra.pick_icon_file(order[:1], {"a.png"}), "a.png")  # a PNG in anydpi is still better than none

    def test_install_extracts_the_icon_and_writes_the_icon_line(self):
        self.install()
        self.assertEqual(self.paths.icon.name, "icon.png")
        self.assertEqual(self.paths.icon.parent, self.paths.root)
        self.assertEqual(self.paths.icon.read_bytes(), ICON_FILES[320][1])
        text = self.desktop()
        self.assertIn("Icon=%s\n" % self.paths.icon, text)
        self.assertTrue(os.path.isabs(str(self.paths.icon)))
        self.assertTrue(text.startswith("[Desktop Entry]\nType=Application\nName=Real Name\nIcon="))
        self.assertIn("Exec=revive-android run com.example.app\n", text)

    def test_no_png_icon_means_no_icon_line(self):
        self.install(densities=(480, 640, 0xFFFE))  # WEBP and XML only
        self.assertNotIn("Icon=", self.desktop())
        self.assertFalse(self.paths.icon.exists())

    def test_no_icon_attribute_or_no_resources_means_no_icon_line(self):
        self.install(icon=None)
        self.assertNotIn("Icon=", self.desktop())
        self.install(icon="ic_launcher.png")  # a literal path is not a resource reference
        self.assertNotIn("Icon=", self.desktop())
        self.install(arsc=False)
        self.assertNotIn("Icon=", self.desktop())
        self.assertFalse(self.paths.icon.exists())

    def test_a_png_that_is_not_a_png_is_not_extracted(self):
        self.install(densities=(320,), zipped={ICON_FILES[320][0]: b"<html>nope</html>"})
        self.assertNotIn("Icon=", self.desktop())
        self.assertFalse(self.paths.icon.exists())

    def test_reinstall_without_an_icon_drops_the_old_one(self):
        self.install()
        self.assertTrue(self.paths.icon.exists())
        self.install(icon=None)
        self.assertFalse(self.paths.icon.exists())
        self.assertNotIn("Icon=", self.desktop())

    def test_remove_deletes_the_icon_too(self):
        self.install()
        self.assertTrue(self.paths.icon.exists())
        ra.cmd_remove("com.example.app", home=self.home, out=self.lines.append)
        self.assertFalse(self.paths.icon.exists())
        self.assertFalse(self.paths.root.exists())
        self.assertFalse(self.paths.desktop.exists())

    def test_desktop_entry_icon_line(self):
        self.assertEqual(ra.desktop_entry("com.example.app", "Example"),
                         "[Desktop Entry]\nType=Application\nName=Example\nExec=revive-android run com.example.app\n"
                         "Terminal=false\nCategories=Android;\n")
        self.assertIn("Name=Example\nIcon=/home/p/icon.png\nExec=", ra.desktop_entry("com.example.app", "Example",
                                                                                        "/home/p/icon.png"))


if __name__ == "__main__":
    unittest.main()
