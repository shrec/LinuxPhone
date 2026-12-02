"""Tests for `revive-market updates` and `upgrade` (and the installed.json record `install` writes).
Run: python tools/market/test_update.py
Standard library only, no network: the relay is FakeRelay from test_relay.py, the APKs are served by the ApkServer of
test_install.py on 127.0.0.1, and revive-android is a stub script that logs every command line and answers
`permissions` the way revive-android's text format does."""
import hashlib
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import test_install  # noqa: E402  (ApkServer; it also loads test_relay, nostr.py and revive-market)
import test_relay  # noqa: E402

market, nostr = test_relay.market, test_relay.nostr
run = test_relay.run
port_tests = test_install.port_tests
APP, OTHER_APP = "com.example.app", "com.example.other"
T1, T2 = 1700000000, 1700000100  # created_at of the first and of the newer release

STUB = '''import json, os, sys
with open(os.environ["REVIVE_STUB_LOG"], "a") as f:
    f.write(json.dumps(sys.argv[1:]) + "\\n")
if sys.argv[1] == "permissions":
    print("Requests: network, files, audio")
    print("Granted: " + os.environ.get("REVIVE_STUB_GRANTED", "none"))
    sys.exit(int(os.environ.get("REVIVE_STUB_PERMISSIONS_EXIT", "0")))
sys.exit(int(os.environ.get("REVIVE_STUB_EXIT", "0")))
'''


class UpdateTests(test_relay.RelayTestCase):
    def setUp(self):
        super().setUp()
        self.tmpdir = self.tmp / "tmp"  # where a download goes
        self.tmpdir.mkdir()
        self.data = self.tmp / "data"
        self.log = self.tmp / "stub.log"
        stub = self.tmp / "revive-android-stub.py"
        stub.write_text(STUB, encoding="utf-8")
        for patcher in (
                mock.patch.object(tempfile, "tempdir", str(self.tmpdir)),
                mock.patch.dict(os.environ, {"XDG_DATA_HOME": str(self.data), "REVIVE_STUB_LOG": str(self.log),
                                             "REVIVE_STUB_EXIT": "0", "REVIVE_STUB_GRANTED": "none"}),
                mock.patch.object(market, "revive_android_command", lambda: [sys.executable, str(stub)])):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.http = test_install.ApkServer()
        self.addCleanup(self.http.stop)
        self.installed_json = self.data / "revive-market" / "installed.json"
        self.fake_relay = self.fake()

    # ------------------------------------------------------------ helpers

    def serve_apk(self, *certs, path="/app.apk"):
        """An APK signed by `certs` (v2 signing block) served at `path`; returns its bytes."""
        blocks = {port_tests.rp.SIG_BLOCK_V2: port_tests.scheme_value([[c] for c in certs])} if certs else {}
        payload = port_tests.signed_apk(blocks)
        self.http.serve(path, payload)
        return payload

    def publish(self, payload, version, code, certs=(), app_id=APP, secret=None, created_at=T1, tag_certs=None,
                path="/app.apk"):
        """Put a release of `app_id` describing `payload` (downloaded from `path`) on the relay; the asset names
        `tag_certs` (default: `certs`, the certificates the APK is signed with)."""
        info = {"package": app_id, "version": version, "version_code": code, "min_sdk": 21, "label": app_id}
        tags = [port_tests.sha(c) for c in (certs if tag_certs is None else tag_certs)]
        self.fake_relay.events.extend(market.build_events(
            secret or self.secret, info, hashlib.sha256(payload).hexdigest(), len(payload), "app.apk",
            self.http.url(path), created_at=created_at, certificates=tags))

    def author_hex(self, secret=None):
        return nostr.pubkey_from_secret(secret or self.secret).hex()

    def install(self, app_id=APP, *extra):
        return run("install", app_id, "--relay", self.fake_relay.url, *extra)

    def installed(self):
        with open(str(self.installed_json), encoding="utf-8") as f:
            return json.load(f)

    def calls(self, command):
        """The argv (after the program) of every logged revive-android call of `command`."""
        if not self.log.exists():
            return []
        lines = [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()]
        return [argv for argv in lines if argv[0] == command]

    def updates(self, *extra):
        return run("updates", "--relay", self.fake_relay.url, *extra)

    def upgrade(self, *args):
        return run("upgrade", *args, "--relay", self.fake_relay.url)

    # ------------------------------------------------------------ what install records

    def test_install_records_the_app(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        code, out, err = self.install(APP, "--sdk-int", "24")
        self.assertEqual(code, 0, err)
        record = self.installed()[APP]
        self.assertEqual(record["app_id"], APP)
        self.assertEqual(record["author"], self.author_hex())
        self.assertEqual((record["version"], record["version_code"]), ("1.0", 1))
        self.assertEqual(record["sha256"], hashlib.sha256(payload).hexdigest())
        self.assertEqual(record["certificates"], [port_tests.sha(port_tests.CERT_A)])  # found in the APK itself
        self.assertEqual(record["sdk_int"], 24)
        self.assertRegex(record["installed_at"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertNotIn("relay", json.dumps(record).lower())  # relay-independent
        self.assertIn("recorded %s" % APP, out)
        self.assertEqual(os.listdir(str(self.installed_json.parent)), ["installed.json"])  # no temporary file left

    def test_the_certificates_recorded_are_those_of_the_apk_not_the_asset_tags(self):
        payload = self.serve_apk(port_tests.CERT_A, port_tests.CERT_B)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A, port_tests.CERT_B], tag_certs=[port_tests.CERT_A])
        code, _, err = self.install()
        self.assertEqual(code, 0, err)
        self.assertEqual(self.installed()[APP]["certificates"],
                         sorted([port_tests.sha(port_tests.CERT_A), port_tests.sha(port_tests.CERT_B)]))

    def test_a_failed_install_records_nothing(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        with mock.patch.dict(os.environ, {"REVIVE_STUB_EXIT": "3"}):
            code, _, _ = self.install()
        self.assertEqual(code, 3)
        self.assertFalse(self.installed_json.exists())
        self.http.serve("/app.apk", bytes(b ^ 1 for b in payload))  # verify refuses the download
        code, _, _ = self.install()
        self.assertEqual(code, 1)
        self.assertFalse(self.installed_json.exists())

    def test_a_reinstall_replaces_the_record_of_the_package(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install()[0], 0)
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)
        self.assertEqual(self.install()[0], 0)
        installed = self.installed()
        self.assertEqual(list(installed), [APP])
        self.assertEqual(installed[APP]["version_code"], 2)

    def test_an_unreadable_installed_json_is_not_overwritten(self):
        self.installed_json.parent.mkdir(parents=True)
        self.installed_json.write_text("{not json", encoding="utf-8")
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        code, _, err = self.install()
        self.assertEqual(code, 0)  # the app is installed; only the record failed
        self.assertIn("not recorded", err)
        self.assertEqual(self.installed_json.read_text(encoding="utf-8"), "{not json")
        code, _, err = self.updates()
        self.assertEqual(code, 1)
        self.assertIn("cannot read", err)

    # ------------------------------------------------------------ updates

    def install_two(self):
        """APP (version_code 1) and OTHER_APP (version_code 1) installed; returns the APK payload."""
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.publish(payload, "1.0", 1, [port_tests.CERT_A], app_id=OTHER_APP)
        self.assertEqual(self.install(APP)[0], 0)
        self.assertEqual(self.install(OTHER_APP)[0], 0)
        self.assertEqual(sorted(self.installed()), [APP, OTHER_APP])
        return payload

    def test_updates_lists_only_a_newer_version_code(self):
        payload = self.install_two()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)  # APP only
        code, out, err = self.updates("--json")
        self.assertEqual(code, 0, err)
        result = json.loads(out)  # stdout is exactly one JSON document
        self.assertEqual(result["checked"], 2)
        self.assertEqual(result["failed"], [])
        self.assertEqual(len(result["updates"]), 1)
        update = result["updates"][0]
        self.assertEqual((update["package"], update["app_id"]), (APP, APP))
        self.assertEqual((update["installed_version"], update["available_version"]), ("1.0", "2.0"))
        self.assertEqual((update["installed_version_code"], update["available_version_code"]), (1, 2))
        self.assertEqual(update["author"], self.author_hex())
        code, out, err = self.updates()
        self.assertEqual(code, 0, err)
        self.assertIn(APP, out)
        self.assertNotIn(OTHER_APP, out)
        self.assertIn("1 update(s) available, 2 app(s) checked", out)

    def test_an_older_or_equal_version_code_is_no_update(self):
        payload = self.install_two()
        self.publish(payload, "0.9", 0, [port_tests.CERT_A], created_at=T2)  # the newest release is older
        self.publish(payload, "1.0b", 1, [port_tests.CERT_A], app_id=OTHER_APP, created_at=T2)  # the same code
        code, out, err = self.updates("--json")
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out), {"updates": [], "checked": 2, "failed": []})

    def test_another_authors_newer_release_is_not_an_update(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install()[0], 0)
        self.publish(payload, "9.0", 9, [port_tests.CERT_A], secret=market.new_secret(), created_at=T2)
        code, out, err = self.updates("--json")
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out)["updates"], [])

    def test_nothing_installed(self):
        code, out, _ = self.updates("--json")
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(out), {"updates": [], "checked": 0, "failed": []})
        self.assertEqual(self.fake_relay.connections, 0)

    def test_a_relay_failure_is_not_no_update(self):
        payload = self.install_two()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)
        code, out, err = run("updates", "--relay", self.dead_url(), "--json", "--timeout", "2")
        self.assertEqual(code, 1)
        self.assertIn("%s: cannot check for an update" % APP, err)
        self.assertIn("%s: cannot check for an update" % OTHER_APP, err)
        result = json.loads(out)
        self.assertEqual(result["updates"], [])
        self.assertEqual(result["checked"], 0)  # nothing was checked: that is not "all current"
        self.assertEqual(sorted(f["package"] for f in result["failed"]), [APP, OTHER_APP])
        code, out, err = run("updates", "--relay", self.dead_url(), "--timeout", "2")
        self.assertEqual(code, 1)
        self.assertIn("could not be checked", out)

    def test_one_failing_app_does_not_hide_the_others(self):
        payload = self.install_two()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)
        real = market.fetch_release

        def flaky(args, action="write"):
            if args.app_id == OTHER_APP:
                raise market.MarketError("no relay could be reached")
            return real(args, action)

        with mock.patch.object(market, "fetch_release", flaky):
            code, out, err = self.updates("--json")
        self.assertEqual(code, 1)
        self.assertIn("%s: cannot check for an update: no relay could be reached" % OTHER_APP, err)
        result = json.loads(out)
        self.assertEqual([u["package"] for u in result["updates"]], [APP])
        self.assertEqual(result["checked"], 1)
        self.assertEqual([f["package"] for f in result["failed"]], [OTHER_APP])

    def test_updates_asks_for_the_recorded_author_and_app(self):
        self.install_two()
        asked = []
        real = market.fetch_release

        def spy(args, action="write"):
            asked.append((args.app_id, args.author))
            return real(args, action)

        with mock.patch.object(market, "fetch_release", spy):
            self.assertEqual(self.updates()[0], 0)
        self.assertEqual(sorted(asked), [(APP, self.author_hex()), (OTHER_APP, self.author_hex())])

    # ------------------------------------------------------------ upgrade

    def install_v1_and_publish_v2(self, v2_certs=(port_tests.CERT_A,), **kwargs):
        """APP 1.0 (signed by CERT_A) installed; a newer 2.0 signed by `v2_certs` is on the relay."""
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install(APP, "--grant", "network")[0], 0)
        self.log.unlink()  # only the calls of the upgrade from here on
        new = self.serve_apk(*v2_certs)
        self.publish(new, "2.0", 2, v2_certs, created_at=T2, **kwargs)
        return new

    def test_upgrade_keeps_the_grants(self):
        new = self.install_v1_and_publish_v2()
        with mock.patch.dict(os.environ, {"REVIVE_STUB_GRANTED": "network, files"}):
            code, out, err = self.upgrade(APP)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.calls("permissions"), [["permissions", APP]])  # read from revive-android
        installs = self.calls("install")
        self.assertEqual(len(installs), 1)
        self.assertEqual(installs[0][2:], ["--grant", "network", "--grant", "files"])
        self.assertTrue(os.path.basename(installs[0][1]).startswith(".revive-market-"))
        record = self.installed()[APP]
        self.assertEqual((record["version"], record["version_code"]), ("2.0", 2))
        self.assertEqual(record["sha256"], hashlib.sha256(new).hexdigest())
        self.assertEqual(record["author"], self.author_hex())
        self.assertEqual(os.listdir(str(self.tmpdir)), [])
        self.assertEqual(json.loads(self.updates("--json")[1])["updates"], [])  # nothing newer now

    def test_upgrade_without_grants_passes_none(self):
        self.install_v1_and_publish_v2()
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.calls("install")[0][2:], [])  # "Granted: none"

    def test_upgrade_reuses_the_recorded_sdk_int(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install(APP, "--sdk-int", "24")[0], 0)
        self.log.unlink()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)
        self.assertEqual(self.upgrade(APP)[0], 0)
        self.assertEqual(self.calls("install")[0][2:], ["--sdk-int", "24"])

    def test_upgrade_refuses_another_signing_certificate(self):
        self.install_v1_and_publish_v2(v2_certs=(port_tests.CERT_B,))  # asset and APK agree: verify passes
        before = self.installed_json.read_bytes()
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("refusing to upgrade %s" % APP, err)
        self.assertIn("signing certificate", err)
        self.assertIn(port_tests.sha(port_tests.CERT_B), err)
        self.assertIn(port_tests.sha(port_tests.CERT_A), err)
        self.assertIn("remove it", err)  # the way to replace the app on purpose
        self.assertEqual(self.calls("install"), [])
        self.assertEqual(self.installed_json.read_bytes(), before)
        self.assertEqual(os.listdir(str(self.tmpdir)), [])

    def test_the_apk_decides_not_the_asset_tags(self):
        # the asset names no certificate at all: the APK's own certificate still has to be the recorded one
        self.install_v1_and_publish_v2(v2_certs=(port_tests.CERT_B,), tag_certs=[])
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("signing certificate", err)
        self.assertEqual(self.calls("install"), [])

    def test_upgrade_refuses_a_certificate_added_to_the_recorded_ones(self):
        self.install_v1_and_publish_v2(v2_certs=(port_tests.CERT_A, port_tests.CERT_B))
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("signing certificate", err)
        self.assertEqual(self.calls("install"), [])

    def test_upgrade_refuses_when_no_certificate_was_recorded(self):
        payload = self.serve_apk()  # an APK without a signature
        self.publish(payload, "1.0", 1)
        self.assertEqual(self.install()[0], 0)
        self.assertEqual(self.installed()[APP]["certificates"], [])
        self.log.unlink()
        self.publish(payload, "2.0", 2, created_at=T2)
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)  # nothing proves it is the same signer
        self.assertIn("none recorded", err)
        self.assertEqual(self.calls("install"), [])

    def test_upgrade_refuses_another_author(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install()[0], 0)
        self.log.unlink()
        thief = market.new_secret()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], secret=thief, created_at=T2)  # same cert, other key
        before = self.installed_json.read_bytes()
        # the recorded author is asked for: the other key's newer release is not even looked at
        code, out, err = self.upgrade(APP)
        self.assertEqual(code, 0, err)
        self.assertIn("up to date", out)
        self.assertEqual(self.calls("install"), [])
        # and when the other author's release is all there is, the upgrade fails
        self.fake_relay.events[:] = [e for e in self.fake_relay.events if e["pubkey"] != self.author_hex()]
        code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("no relay has %s by that author" % APP, err)
        self.assertEqual(self.calls("install"), [])
        # even if a relay answered with the other author's release, it is refused by name before any download
        other = self.author_hex(thief)

        def answer(args, action="write"):
            return [e for e in self.fake_relay.events if e["kind"] == 3063 and e["pubkey"] == other], other

        with mock.patch.object(market, "fetch_release", answer):
            code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("same author", err)
        self.assertEqual(self.calls("install"), [])
        self.assertEqual(self.http.requests, ["/app.apk"])  # only the first install ever downloaded
        self.assertEqual(self.installed_json.read_bytes(), before)

    def test_upgrade_when_up_to_date_installs_nothing(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.assertEqual(self.install()[0], 0)
        self.log.unlink()
        code, out, err = self.upgrade(APP)
        self.assertEqual(code, 0, err)
        self.assertIn("up to date", out)
        self.assertEqual(self.calls("install"), [])

    def test_upgrade_failure_keeps_the_old_record(self):
        self.install_v1_and_publish_v2()
        before = self.installed_json.read_bytes()
        with mock.patch.dict(os.environ, {"REVIVE_STUB_EXIT": "3"}):
            code, _, _ = self.upgrade(APP)
        self.assertEqual(code, 3)
        self.assertEqual(self.installed_json.read_bytes(), before)

    def test_upgrade_stops_when_the_grants_cannot_be_read(self):
        self.install_v1_and_publish_v2()
        with mock.patch.dict(os.environ, {"REVIVE_STUB_PERMISSIONS_EXIT": "2"}):
            code, _, err = self.upgrade(APP)
        self.assertEqual(code, 1)
        self.assertIn("cannot read the grants", err)
        self.assertEqual(self.calls("install"), [])

    def test_upgrade_all(self):
        payload = self.install_two()
        self.log.unlink()
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], created_at=T2)  # APP only
        code, out, err = run("upgrade", "--all", "--relay", self.fake_relay.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(len(self.calls("install")), 1)
        installed = self.installed()
        self.assertEqual((installed[APP]["version_code"], installed[OTHER_APP]["version_code"]), (2, 1))
        self.assertIn("%s is up to date" % OTHER_APP, out)

    def test_upgrade_all_goes_on_after_a_refusal(self):
        payload = self.install_two()
        self.log.unlink()
        bad = self.serve_apk(port_tests.CERT_B, path="/b.apk")  # APP's newer release: another certificate
        self.publish(bad, "2.0", 2, [port_tests.CERT_B], created_at=T2, path="/b.apk")
        self.publish(payload, "2.0", 2, [port_tests.CERT_A], app_id=OTHER_APP, created_at=T2)
        code, _, err = run("upgrade", "--all", "--relay", self.fake_relay.url)
        self.assertEqual(code, 1)
        self.assertIn("refusing to upgrade %s" % APP, err)
        self.assertEqual(len(self.calls("install")), 1)  # OTHER_APP was upgraded
        installed = self.installed()
        self.assertEqual((installed[APP]["version_code"], installed[OTHER_APP]["version_code"]), (1, 2))

    def test_upgrade_needs_an_app_xor_all(self):
        self.install_two()
        for argv in ((), (APP, "--all")):
            code, _, err = self.upgrade(*argv)
            self.assertEqual(code, 1)
            self.assertIn("APP_ID or give --all", err)
        code, _, err = self.upgrade("com.example.unknown")
        self.assertEqual(code, 1)
        self.assertIn("is not in", err)

    # ------------------------------------------------------------ the file

    def test_installed_json_is_written_atomically(self):
        payload = self.serve_apk(port_tests.CERT_A)
        self.publish(payload, "1.0", 1, [port_tests.CERT_A])
        self.publish(payload, "1.0", 1, [port_tests.CERT_A], app_id=OTHER_APP)
        self.assertEqual(self.install(APP)[0], 0)
        before = self.installed_json.read_bytes()
        folder = str(self.installed_json.parent)
        replaced, real = [], os.replace

        def spy(src, dst):
            replaced.append((src, dst))
            return real(src, dst)

        with mock.patch.object(os, "replace", spy):
            self.assertEqual(self.install(OTHER_APP)[0], 0)
        mine = [r for r in replaced if r[1] == str(self.installed_json)]
        self.assertEqual(len(mine), 1)  # one rename of a finished temporary file in the same folder
        self.assertEqual(os.path.dirname(mine[0][0]), folder)
        self.assertNotEqual(mine[0][0], mine[0][1])
        self.assertEqual(sorted(self.installed()), [APP, OTHER_APP])
        self.assertEqual(os.listdir(folder), ["installed.json"])
        # a failure in the rename: the old file is intact, no temporary file is left
        self.installed_json.write_bytes(before)
        with mock.patch.object(os, "replace", side_effect=OSError("disk gone")):
            with self.assertRaises(market.MarketError):
                market.save_installed({"x": {"app_id": "x"}})
        self.assertEqual(self.installed_json.read_bytes(), before)
        self.assertEqual(os.listdir(folder), ["installed.json"])
        # a failure while writing: the same
        with mock.patch.object(json, "dump", side_effect=ValueError("not serialisable")):
            with self.assertRaises(ValueError):
                market.save_installed({"x": {"app_id": "x"}})
        self.assertEqual(self.installed_json.read_bytes(), before)
        self.assertEqual(os.listdir(folder), ["installed.json"])

    def test_the_default_location(self):
        env = {k: v for k, v in os.environ.items() if k != "XDG_DATA_HOME"}
        with mock.patch.dict(os.environ, env, clear=True):
            self.assertEqual(market.installed_path(),
                             Path(os.path.expanduser("~")) / ".local" / "share" / "revive-market" / "installed.json")
        with mock.patch.dict(os.environ, {"XDG_DATA_HOME": "/somewhere"}):
            self.assertEqual(market.installed_path(), Path("/somewhere") / "revive-market" / "installed.json")


class ParseGrantedTests(unittest.TestCase):
    def test_the_granted_line_of_revive_android(self):
        text = "Requests: network, files, audio\nGranted: network, files\nNot available in the sandbox: camera\n"
        self.assertEqual(market.parse_granted(text), ["network", "files"])
        self.assertEqual(market.parse_granted("Requests: nothing that needs a grant\nGranted: none\n"), [])
        self.assertEqual(market.parse_granted("Granted: audio"), ["audio"])

    def test_no_granted_line_is_an_error(self):
        with self.assertRaises(market.MarketError):
            market.parse_granted("Requests: network\n")


if __name__ == "__main__":
    unittest.main()
