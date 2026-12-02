"""Tests for `revive-market install`. Run: python tools/market/test_install.py
Standard library only, no network: the relay is FakeRelay from test_relay.py, the APK is served by an http.server
thread on 127.0.0.1, and revive-android is a stub script that records its command line."""
import hashlib
import http.server
import io
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
sys.path.insert(0, str(HERE))

import test_relay  # noqa: E402  (the fake relay and the helpers; it also loads nostr.py and revive-market)

market, nostr = test_relay.market, test_relay.nostr
run = test_relay.run
port_tests = test_relay.load("test_revive_port_helpers", HERE.parent / "revive-port" / "test_revive_port.py")
APP = "com.example.app"

STUB = '''import hashlib, json, os, sys
with open(sys.argv[2], "rb") as f:
    data = f.read()
with open(os.environ["REVIVE_STUB_RECORD"], "w") as f:
    json.dump({"argv": sys.argv[1:], "sha256": hashlib.sha256(data).hexdigest(), "size": len(data)}, f)
sys.exit(int(os.environ.get("REVIVE_STUB_EXIT", "0")))
'''


class ApkServer:
    """http.server on 127.0.0.1 with one route per path; remembers every request and how much body it sent."""

    def __init__(self):
        self.routes, self.requests, self.sent = {}, [], 0
        owner = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"  # a body without Content-Length ends when the connection does

            def log_message(self, *args):
                pass

            def do_GET(self):
                owner.requests.append(self.path)
                route = owner.routes.get(self.path)
                if route is None:
                    self.send_error(404)
                else:
                    route(self)

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def url(self, path="/app.apk"):
        return "http://127.0.0.1:%d%s" % (self.port, path)

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()

    def serve(self, path, body):
        def route(handler):
            handler.send_response(200)
            handler.send_header("Content-Length", str(len(body)))
            handler.end_headers()
            handler.wfile.write(body)
            self.sent += len(body)
        self.routes[path] = route

    def serve_unannounced(self, path, body):
        """Send `body` with no Content-Length and close the connection after it (HTTP/1.0 style)."""
        def route(handler):
            handler.send_response(200)
            handler.end_headers()
            handler.wfile.write(body)
            self.sent += len(body)
            handler.close_connection = True
        self.routes[path] = route

    def stream(self, path, total, announce=None):
        """Answer with up to `total` bytes and no Content-Length; with `announce`, only a Content-Length header."""
        def route(handler):
            handler.send_response(200)
            if announce is not None:
                handler.send_header("Content-Length", str(announce))
            handler.end_headers()
            if announce is not None:
                return
            chunk = b"A" * 65536
            try:
                while self.sent < total:
                    handler.wfile.write(chunk)
                    handler.wfile.flush()
                    self.sent += len(chunk)
            except OSError:
                pass  # the client hung up: that is the point
        self.routes[path] = route

    def redirect(self, path, location):
        def route(handler):
            handler.send_response(302)
            handler.send_header("Location", location)
            handler.send_header("Content-Length", "0")
            handler.end_headers()
        self.routes[path] = route


def release_for(secret, payload, url, version="1.0", name=None, certificates=()):
    """[asset, release, app] for APP whose asset describes `payload` (and names the signing certificate hashes in
    `certificates`) and is downloaded from `url`."""
    info = {"package": APP, "version": version, "version_code": 1, "min_sdk": 21, "label": "Example App"}
    return market.build_events(secret, info, hashlib.sha256(payload).hexdigest(), len(payload), "app.apk", url,
                               created_at=1700000000, name=name, certificates=certificates)


def without_size(secret, events):
    """The same release with an asset that has no size tag (re-signed: the ids change)."""
    asset, release, app = events
    asset2 = nostr.sign_event(secret, 3063, [t for t in asset["tags"] if t[0] != "size"], "", asset["created_at"])
    tags = [["e", asset2["id"]] if t[0] == "e" else t for t in release["tags"]]
    return [asset2, nostr.sign_event(secret, 30063, tags, "", release["created_at"]), app]


class InstallTests(test_relay.RelayTestCase):
    def setUp(self):
        super().setUp()
        self.tmpdir = self.tmp / "tmp"  # where an install without --keep puts its temporary file
        self.tmpdir.mkdir()
        self.record = self.tmp / "record.json"
        stub = self.tmp / "revive-android-stub.py"
        stub.write_text(STUB, encoding="utf-8")
        for patcher in (
                mock.patch.object(tempfile, "tempdir", str(self.tmpdir)),
                mock.patch.dict(os.environ, {"REVIVE_STUB_RECORD": str(self.record), "REVIVE_STUB_EXIT": "0"}),
                mock.patch.object(market, "revive_android_command", lambda: [sys.executable, str(stub)])):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.http = ApkServer()
        self.addCleanup(self.http.stop)
        self.payload = os.urandom(4096)
        self.http.serve("/app.apk", self.payload)

    def publish(self, events=None):
        fake = self.fake()
        fake.events.extend(events if events is not None else release_for(self.secret, self.payload,
                                                                         self.http.url()))
        return fake

    def install(self, fake, *extra):
        return run("install", APP, "--relay", fake.url, *extra)

    def recorded(self):
        with open(str(self.record), encoding="utf-8") as f:
            return json.load(f)

    def assert_nothing_installed(self):
        self.assertFalse(self.record.exists(), "revive-android was run")
        self.assertEqual(os.listdir(str(self.tmpdir)), [])  # and the temporary file is gone

    # ------------------------------------------------------------ the happy path

    def test_install_end_to_end(self):
        fake = self.publish()
        code, out, err = self.install(fake, "--grant", "network,files", "--grant", "audio", "--sdk-int", "24")
        self.assertEqual(code, 0, err)
        record = self.recorded()
        argv = record["argv"]
        self.assertEqual((argv[0], argv[2:]), ("install", ["--grant", "network,files", "--grant", "audio",
                                                          "--sdk-int", "24"]))
        self.assertEqual(record["sha256"], hashlib.sha256(self.payload).hexdigest())  # the APK it was handed
        self.assertEqual(record["size"], len(self.payload))
        # downloaded next to the final location (here: the temporary folder) and removed afterwards
        self.assertEqual(os.path.dirname(argv[1]), str(self.tmpdir))
        self.assertTrue(os.path.basename(argv[1]).startswith(".revive-market-"))
        self.assertFalse(os.path.exists(argv[1]))
        self.assertEqual(os.listdir(str(self.tmpdir)), [])
        trust = [line for line in out.splitlines() if line.startswith("trust:")]
        self.assertEqual(len(trust), 1)  # no key and no trusted keys: information only
        self.assertIn("no roots yet", trust[0])
        self.assertIn("verified", out)
        self.assertEqual(self.http.requests, ["/app.apk"])

    def test_without_grants_or_sdk_int_none_are_passed(self):
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 0, err)
        self.assertEqual(self.recorded()["argv"][2:], [])

    def test_exit_status_is_that_of_revive_android(self):
        with mock.patch.dict(os.environ, {"REVIVE_STUB_EXIT": "3"}):
            code, _, _ = self.install(self.publish())
        self.assertEqual(code, 3)
        self.assertTrue(self.record.exists())
        self.assertEqual(os.listdir(str(self.tmpdir)), [])  # removed whatever happened

    def test_trust_line_is_the_one_reviews_prints(self):
        fake = self.publish()
        author = nostr.npub_encode(bytes.fromhex(release_for(self.secret, self.payload, "http://x/")[0]["pubkey"]))
        self.assertEqual(run("key", "new")[0], 0)  # your own key is a root
        self.assertEqual(run("review", APP, "--author", author, "--rating", "5", "--relay", fake.url)[0], 0)
        code, out, err = self.install(fake)
        self.assertEqual(code, 0, err)
        score = next(ln for ln in run("reviews", APP, "--author", author, "--relay", fake.url)[1].splitlines()
                     if ln.startswith("score:"))
        self.assertIn("score: 5.00 / 5", score)
        trust = next(ln for ln in out.splitlines() if ln.startswith("trust:"))
        self.assertIn(score, trust)

    def test_trust_is_not_a_gate(self):
        def fail(*args):
            raise market.MarketError("no relay could be reached")

        with mock.patch.object(market, "collect_reviews", fail):
            code, out, _ = self.install(self.publish())
        self.assertEqual(code, 0)
        self.assertIn("score unavailable (no relay could be reached)", out)

    # ------------------------------------------------------------ the signing certificate

    def signed_payload(self, *certs):
        """An APK (v2 signing block, one signer per certificate) served at /app.apk; returns its bytes."""
        blocks = {port_tests.rp.SIG_BLOCK_V2: port_tests.scheme_value([[c] for c in certs])} if certs else {}
        self.payload = port_tests.signed_apk(blocks)
        self.http.serve("/app.apk", self.payload)
        return self.payload

    def test_a_matching_certificate_installs(self):
        payload = self.signed_payload(port_tests.CERT_A)
        events = release_for(self.secret, payload, self.http.url(), certificates=[port_tests.sha(port_tests.CERT_A)])
        self.assertEqual(market.tag_values(events[0], "apk_certificate_hash"), [port_tests.sha(port_tests.CERT_A)])
        code, out, err = self.install(self.publish(events))
        self.assertEqual(code, 0, err)
        self.assertEqual(self.recorded()["sha256"], hashlib.sha256(payload).hexdigest())
        self.assertIn("signing certificate matches", out)

    def test_a_different_certificate_installs_nothing(self):
        self.signed_payload(port_tests.CERT_B)  # the bytes the release names, but signed by another key
        events = release_for(self.secret, self.payload, self.http.url(),
                             certificates=[port_tests.sha(port_tests.CERT_A)])
        keep = self.tmp / "kept.apk"
        for extra in ((), ("--keep", str(keep))):
            code, _, err = self.install(self.publish(events), *extra)
            self.assertEqual(code, 1)
            self.assertIn("FAIL: APK signing certificate %s does not match asset apk_certificate_hash %s" % (
                port_tests.sha(port_tests.CERT_B), port_tests.sha(port_tests.CERT_A)), err)
            self.assertIn("nothing was installed", err)
            self.assert_nothing_installed()
            self.assertFalse(keep.exists())

    def test_an_asset_without_a_certificate_tag_installs_and_says_so(self):
        for payload in (self.payload, self.signed_payload(port_tests.CERT_A)):  # unsigned bytes, then a signed APK
            self.http.serve("/app.apk", payload)
            code, out, err = self.install(self.publish(release_for(self.secret, payload, self.http.url())))
            self.assertEqual(code, 0, err)
            self.assertIn("note: the asset has no apk_certificate_hash tag", out)
            self.assertNotIn("FAIL", err)
            self.record.unlink()

    # ------------------------------------------------------------ nothing unverified is installed

    def test_hash_mismatch_installs_nothing(self):
        self.http.serve("/app.apk", bytes(b ^ 1 for b in self.payload))  # same size, other bytes
        keep = self.tmp / "kept.apk"
        for extra in ((), ("--keep", str(keep))):
            code, _, err = self.install(self.publish(), *extra)
            self.assertEqual(code, 1)
            self.assertIn("does not match asset x", err)
            self.assertIn("nothing was installed", err)
            self.assert_nothing_installed()
            self.assertFalse(keep.exists())  # --keep keeps only a verified APK
            self.assertEqual([n for n in os.listdir(str(self.tmp)) if n.startswith(".revive-market-")], [])

    def test_size_mismatch_installs_nothing(self):
        self.http.serve("/app.apk", self.payload[:-1])  # one byte short: verify refuses it
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 1)
        self.assertIn("does not match asset size", err)
        self.assert_nothing_installed()
        # one byte too many, announced by Content-Length: refused before reading
        self.http.serve("/app.apk", self.payload + b"x")
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 1)
        self.assertIn("announces %d bytes, more than the %d" % (len(self.payload) + 1, len(self.payload)), err)
        self.assert_nothing_installed()
        # one byte too many with no Content-Length (the body ends when the connection does): the read cap stops it
        self.http.serve_unannounced("/app.apk", self.payload + b"x")
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 1)
        self.assertNotIn("announces", err)
        self.assertIn("larger than the %d bytes" % len(self.payload), err)
        self.assert_nothing_installed()

    def test_size_over_the_limit_stops_early(self):
        total = 32 << 20
        self.http.stream("/app.apk", total)  # more than the size tag, no Content-Length: read until the cap
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 1)
        self.assertIn("larger than the %d bytes" % len(self.payload), err)
        self.assertLess(self.http.sent, total)  # the client hung up long before the end
        self.assert_nothing_installed()
        self.http.sent = 0
        self.http.stream("/app.apk", total, announce=total)  # announced up front: refused before reading a byte
        code, _, err = self.install(self.publish())
        self.assertEqual(code, 1)
        self.assertIn("announces", err)
        self.assertEqual(self.http.sent, 0)
        self.assert_nothing_installed()

    def test_an_asset_without_a_size_tag_is_capped_and_then_refused_by_verify(self):
        events = without_size(self.secret, release_for(self.secret, self.payload, self.http.url()))
        self.assertEqual(market.verify_events(events), [])  # a legal release, only without a size
        with mock.patch.object(market, "MAX_DOWNLOAD", 100):
            total = 8 << 20
            self.http.stream("/app.apk", total)
            code, _, err = self.install(self.publish(events))
            self.assertEqual(code, 1)
            self.assertIn("larger than the 100 bytes", err)
            self.assertLess(self.http.sent, total)
            self.assert_nothing_installed()
            self.http.serve("/app.apk", b"tiny")  # within the cap, but verify wants the size tag to compare
            code, _, err = self.install(self.publish(events))
            self.assertEqual(code, 1)
            self.assertIn("missing tag 'size'", err)
            self.assert_nothing_installed()

    def test_download_errors_install_nothing(self):
        events = release_for(self.secret, self.payload, self.http.url("/missing.apk"))
        code, _, err = self.install(self.publish(events))
        self.assertEqual(code, 1)
        self.assertIn("cannot download", err)
        self.assertIn("404", err)
        self.assert_nothing_installed()
        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
        sock.close()  # nothing listens here any more
        events = release_for(self.secret, self.payload, "http://127.0.0.1:%d/app.apk" % port)
        code, _, err = self.install(self.publish(events))
        self.assertEqual(code, 1)
        self.assertIn("cannot download", err)
        self.assert_nothing_installed()

    def test_only_http_and_https_urls(self):
        for url in ("file:///etc/hostname", "ftp://127.0.0.1/app.apk", "app.apk", "http://"):
            code, _, err = self.install(self.publish(release_for(self.secret, self.payload, url)))
            self.assertEqual(code, 1, url)
            self.assertIn("not an http or https address", err)
            self.assert_nothing_installed()
        self.assertEqual(self.http.requests, [])

    def test_redirects_stay_on_http_and_https(self):
        self.http.redirect("/old.apk", "/app.apk")
        code, _, err = self.install(self.publish(release_for(self.secret, self.payload, self.http.url("/old.apk"))))
        self.assertEqual(code, 0, err)
        self.assertEqual(self.http.requests, ["/old.apk", "/app.apk"])
        self.record.unlink()
        # file://: CPython's own redirect handler refuses it before ours runs
        self.http.redirect("/bad.apk", "file:///etc/hostname")
        code, _, err = self.install(self.publish(release_for(self.secret, self.payload, self.http.url("/bad.apk"))))
        self.assertEqual(code, 1)
        self.assertIn("cannot download", err)
        self.assert_nothing_installed()
        # ftp:// gets through to redirect_request, where our own check refuses it
        self.http.redirect("/ftp.apk", "ftp://127.0.0.1/app.apk")
        code, _, err = self.install(self.publish(release_for(self.secret, self.payload, self.http.url("/ftp.apk"))))
        self.assertEqual(code, 1)
        self.assertIn("not http or https", err)
        self.assert_nothing_installed()

    def test_environment_proxies_are_ignored(self):
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            dead = "http://127.0.0.1:%d" % sock.getsockname()[1]  # bound, never listening: a connect would be refused
        with mock.patch.dict(os.environ, {"http_proxy": dead, "HTTP_PROXY": dead, "https_proxy": dead,
                                          "HTTPS_PROXY": dead, "all_proxy": dead, "ALL_PROXY": dead,
                                          "no_proxy": "", "NO_PROXY": ""}):  # no bypass for 127.0.0.1
            code, _, err = self.install(self.publish())
        self.assertEqual(code, 0, err)
        self.assertEqual(self.http.requests, ["/app.apk"])  # it reached the server directly
        self.assertEqual(self.recorded()["sha256"], hashlib.sha256(self.payload).hexdigest())
        self.assertEqual(os.listdir(str(self.tmpdir)), [])

    # ------------------------------------------------------------ the author rule

    def test_several_authors_without_author_download_nothing(self):
        other = market.new_secret()
        mine = release_for(self.secret, self.payload, self.http.url(), "1.0", "Example")
        theirs = release_for(other, self.payload, self.http.url(), "2.0", "Example fork")
        fake = self.publish(mine + theirs)
        code, out, err = self.install(fake)
        self.assertEqual(code, 1)
        self.assertIn("--author", err)
        for events in (mine, theirs):
            self.assertIn(nostr.npub_encode(bytes.fromhex(events[0]["pubkey"])), out)  # both are listed
        self.assertNotIn("trust:", out)
        self.assertEqual(self.http.requests, [])  # nothing downloaded
        self.assert_nothing_installed()
        npub = nostr.npub_encode(bytes.fromhex(theirs[0]["pubkey"]))
        code, out, err = self.install(fake, "--author", npub)
        self.assertEqual(code, 0, err)
        self.assertIn(npub, next(ln for ln in out.splitlines() if ln.startswith("trust:")))
        self.assertEqual(self.http.requests, ["/app.apk"])

    def test_nothing_found(self):
        code, _, err = self.install(self.fake())
        self.assertEqual(code, 1)
        self.assertIn("no relay has %s" % APP, err)
        self.assertEqual(self.http.requests, [])

    # ------------------------------------------------------------ --keep

    def test_keep_keeps_the_verified_apk(self):
        keep = self.tmp / "kept" / "app.apk"
        keep.parent.mkdir()
        code, _, err = self.install(self.publish(), "--keep", str(keep))
        self.assertEqual(code, 0, err)
        self.assertEqual(keep.read_bytes(), self.payload)
        self.assertEqual(self.recorded()["argv"][1], str(keep))  # revive-android got the kept file
        self.assertEqual(os.listdir(str(keep.parent)), ["app.apk"])  # no temporary file left beside it
        self.assertEqual(os.listdir(str(self.tmpdir)), [])  # the download went next to the final location
        keep.unlink()
        with mock.patch.dict(os.environ, {"REVIVE_STUB_EXIT": "1"}):
            code, _, _ = self.install(self.publish(), "--keep", str(keep))
        self.assertEqual(code, 1)  # a failed install does not delete what was asked to be kept
        self.assertEqual(keep.read_bytes(), self.payload)

    def test_keep_in_a_missing_folder_fails_before_downloading(self):
        code, _, err = self.install(self.publish(), "--keep", str(self.tmp / "nope" / "app.apk"))
        self.assertEqual(code, 1)
        self.assertIn("is not a folder", err)
        self.assertEqual(self.http.requests, [])

    # ------------------------------------------------------------ who is contacted

    def test_only_the_listed_relays_and_the_asset_url_are_contacted(self):
        fake = self.publish()
        decoy_relay, decoy_http = self.fake(), ApkServer()
        self.addCleanup(decoy_http.stop)
        decoy_relay.events.extend(release_for(self.secret, self.payload, decoy_http.url()))
        seen, original = [], socket.socket.connect

        def spy(sock, address):
            seen.append(address)
            return original(sock, address)

        with mock.patch.object(socket.socket, "connect", spy):
            code, _, err = self.install(fake)
        self.assertEqual(code, 0, err)
        relay_port = fake.srv.getsockname()[1]
        self.assertEqual(set(seen), {("127.0.0.1", relay_port), ("127.0.0.1", self.http.port)})
        self.assertEqual((decoy_relay.connections, decoy_http.requests), (0, []))

    def test_revive_android_is_looked_up_before_anything_is_contacted(self):
        fake = self.publish()

        def missing():
            raise market.MarketError("revive-android not found (looked on PATH)")

        with mock.patch.object(market, "revive_android_command", missing):
            code, _, err = self.install(fake)
        self.assertEqual(code, 1)
        self.assertIn("revive-android not found", err)
        self.assertEqual((fake.connections, self.http.requests), (0, []))

    def test_invalid_sdk_int_is_refused(self):
        for bad in ("0", "-3", "x"):
            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                run("install", APP, "--sdk-int", bad)


class RealLookupTests(unittest.TestCase):
    """revive_android_command() itself, not the stub."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="revive-install-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)

    def test_path_then_checkout_then_error(self):
        checkout = HERE.parent / "atl" / "revive-android"
        with mock.patch("shutil.which", return_value="/usr/bin/revive-android"):
            self.assertEqual(market.revive_android_command(), ["/usr/bin/revive-android"])
        with mock.patch("shutil.which", return_value=None):
            if checkout.is_file():
                self.assertEqual(market.revive_android_command(), [sys.executable, str(checkout)])
            with mock.patch.object(market, "HERE", self.tmp / "market"):
                with self.assertRaisesRegex(market.MarketError, "revive-android not found"):
                    market.revive_android_command()

    @unittest.skipIf(os.name == "nt", "needs a #! script on PATH")
    def test_a_script_on_path_is_found(self):
        bindir = self.tmp / "bin"
        bindir.mkdir()
        script = bindir / "revive-android"
        script.write_text("#!%s\n%s" % (sys.executable, STUB), encoding="utf-8")
        os.chmod(str(script), 0o755)
        with mock.patch.dict(os.environ, {"PATH": str(bindir) + os.pathsep + os.environ.get("PATH", "")}):
            self.assertEqual(market.revive_android_command(), [str(script)])


@unittest.skipIf(os.name == "nt", "build.sh's install commands are POSIX shell")
class BuildHookTests(unittest.TestCase):
    """The market install commands of build.sh's `android` bundle, run into a temporary root."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="revive-root-"))
        self.addCleanup(shutil.rmtree, str(self.root), True)

    def test_install_and_run_through_the_symlink(self):
        text = (REPO / "build.sh").read_text(encoding="utf-8")
        found = re.search(r"MARKET_INSTALL='([^']*)'", text)
        self.assertIsNotNone(found, "build.sh has no MARKET_INSTALL")
        self.assertIn('--customize-hook="SRC=\\"$SRC\\"; $MARKET_INSTALL"', text)  # and the android hook runs it
        subprocess.run(["sh", "-c", 'SRC="%s"; %s' % (REPO, found.group(1)), "sh", str(self.root)], check=True)
        lib = self.root / "usr" / "lib" / "revive" / "market"
        self.assertEqual(sorted(os.listdir(str(lib))), ["nostr.py", "relay.py", "revive-market", "revive_market.py",
                                                       "wot.py"])
        for name in os.listdir(str(lib)):
            data = (lib / name).read_bytes()
            self.assertNotIn(b"\r", data)
            self.assertEqual(data, (HERE / name).read_bytes().replace(b"\r", b""))
        self.assertEqual(os.stat(str(lib / "revive-market")).st_mode & 0o777, 0o755)
        self.assertEqual(os.stat(str(lib / "nostr.py")).st_mode & 0o777, 0o644)
        self.assertEqual(os.stat(str(lib / "revive_market.py")).st_mode & 0o777, 0o644)
        link = self.root / "usr" / "bin" / "revive-market"
        self.assertTrue(link.is_symlink())
        self.assertEqual(os.readlink(str(link)), "../lib/revive/market/revive-market")
        self.assertEqual((lib / "revive-market").read_text(encoding="utf-8").splitlines()[0], "#!/usr/bin/python3")
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        for args in (["--help"], ["install", "--help"]):
            done = subprocess.run([sys.executable, str(link)] + args, cwd=str(self.root), env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
            self.assertEqual(done.returncode, 0, done.stderr)  # revive_market.py and nostr.py found next to the real file
            self.assertIn("usage: revive-market", done.stdout)
        self.assertIn("--keep", done.stdout)
        done = subprocess.run([sys.executable, str(link), "key", "show"], cwd=str(self.root),
                              env=dict(env, XDG_CONFIG_HOME=str(self.root / "cfg")),
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 1)  # it ran: "no key", not an import error
        self.assertIn("no key at", done.stderr)


if __name__ == "__main__":
    # the --proxy/--tor tests (they build on ApkServer above) run with this suite
    from test_tor import SocksClientTests, TorCommandTests, TorInstallTests, BuildBundleTests  # noqa: F401
    unittest.main()
