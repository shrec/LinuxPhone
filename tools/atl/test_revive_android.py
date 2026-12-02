"""Tests for revive-android: no bwrap and no phone needed; a temp HOME and a synthetic APK are used.

    python tools/atl/test_revive_android.py
"""
import contextlib
import importlib.machinery
import importlib.util
import io
import json
import os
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


ra = _load("revive_android", HERE / "revive-android")
rp_tests = _load("revive_port_tests", HERE.parent / "revive-port" / "test_revive_port.py")  # its axml builder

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
                                                          "ACCESS_FINE_LOCATION"), label="Example App"):
    main_filter = ("intent-filter", {}, [("action", {"android:name": "android.intent.action.MAIN"}, []),
                                         ("category", {"android:name": "android.intent.category.LAUNCHER"}, [])])
    app_attrs = {"android:label": label} if label else {}
    return ("manifest", {"package": package}, [
        ("uses-sdk", {"android:minSdkVersion": 21, "android:targetSdkVersion": 33}, []),
        *[("uses-permission", {"android:name": "android.permission." + p}, []) for p in permissions],
        ("application", app_attrs, [("activity", {"android:name": ".Main"}, [main_filter])]),
    ])


def write_apk(directory, tree=None, name="app.apk"):
    path = Path(directory) / name
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("AndroidManifest.xml", rp_tests.build_axml(tree or manifest_tree()))
    return str(path)


class SandboxArgvTests(unittest.TestCase):
    def test_network_only_with_the_grant(self):
        self.assertNotIn("--share-net", argv_for(["camera", "audio", "files"]))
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
        without = argv_for(["network", "audio", "files"])
        for dev in ("/dev/video0", "/dev/video1", "/dev/media0"):
            self.assertNotIn(dev, without)
        granted = argv_for(["camera"])
        for dev in ("/dev/video0", "/dev/video1", "/dev/media0"):
            self.assertTrue(has_seq(granted, "--dev-bind", dev, dev))

    def test_audio_sockets_only_with_the_grant(self):
        without = argv_for(["network", "camera", "files"])
        self.assertNotIn(RUN + "/pipewire-0", without)
        self.assertNotIn(RUN + "/pulse/native", without)
        granted = argv_for(["audio"])
        self.assertTrue(has_seq(granted, "--ro-bind", RUN + "/pipewire-0", RUN + "/pipewire-0"))
        self.assertTrue(has_seq(granted, "--ro-bind", RUN + "/pulse/native", RUN + "/pulse/native"))
        only_pulse = argv_for(["audio"], existing={RUN + "/pulse/native"})  # missing sockets are skipped
        self.assertNotIn(RUN + "/pipewire-0", only_pulse)

    def test_home_folders_only_with_files(self):
        without = argv_for(["network", "camera", "audio"])
        for folder in ("Documents", "Pictures"):
            self.assertNotIn(HOME + "/" + folder, without)
        granted = argv_for(["files"])
        self.assertTrue(has_seq(granted, "--bind", HOME + "/Documents", HOME + "/Documents"))
        self.assertTrue(has_seq(granted, "--bind", HOME + "/Pictures", HOME + "/Pictures"))
        self.assertNotIn(HOME + "/Music", granted)  # does not exist on the host

    def test_real_session_bus_is_never_bound(self):
        argv = argv_for(["network", "camera", "audio", "files"])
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
            "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + RUN + "/bus", "LANG": "ka_GE.UTF-8", "LC_ALL": "C"})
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
        self.assertEqual(group("android.permission.RECORD_AUDIO"), "audio")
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
        self.assertEqual(ra.parse_groups(["network,camera", "audio", "network"]), ["network", "camera", "audio"])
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


class ManifestParserTests(unittest.TestCase):
    def test_the_parser_comes_from_revive_port(self):
        port = ra.load_port()
        self.assertTrue(callable(port.parse_axml) and callable(port.manifest_info))
        self.assertNotIn("def parse_axml", (HERE / "revive-android").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
