"""Tests for --proxy / --tor: relay.py's SOCKS5 client and revive-market through a SOCKS5 proxy.
Run: python tools/market/test_tor.py   (test_install.py runs these too)
Standard library only, no network: the proxy is FakeSocks, a threaded SOCKS5 server on 127.0.0.1 written in this
file (independently of relay.py). It accepts "no authentication", records what was asked of it (command, address
type, host, port) and then relays bytes to the fake relay (test_relay.FakeRelay) or the local http server of
test_install.ApkServer that the test names for that host and port."""
import contextlib
import hashlib
import json
import os
import socket
import struct
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import test_relay  # noqa: E402  (the fake relay and the helpers; it also loads nostr.py and revive-market)
import test_install  # noqa: E402  (ApkServer, release_for, the revive-android stub)

market, nostr, relay = test_relay.market, test_relay.nostr, test_relay.relay
run = test_relay.run
APP = test_install.APP
REPO = HERE.parent.parent
CONNECT, ATYP_DOMAIN = 1, 3


def recv_exact(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise EOFError()
        data += chunk
    return data


def pump(src, dst):
    try:
        while True:
            data = src.recv(65536)
            if not data:
                break
            dst.sendall(data)
    except OSError:
        pass
    finally:
        for sock in (src, dst):
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


class FakeSocks:
    """A SOCKS5 server for one test. `routes` maps (host, port) as the client asked for it to the real (address,
    port) to connect to; anything else is answered with "host unreachable"."""

    def __init__(self, routes=None):
        self.routes = dict(routes or {})
        self.greetings = []  # (version, methods) of every connection
        self.requests = []  # (command, address type, host, port) of every request
        self.refuse_auth = False  # answer "no acceptable method"
        self.garbage = False  # answer the greeting with something that is not SOCKS5
        self.hang_up = False  # close the connection after the greeting
        self.reply = 0  # a non-zero reply code for every request
        self._stop = threading.Event()
        self._conns = []
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.srv.settimeout(0.1)
        self.url = "socks5h://127.0.0.1:%d" % self.srv.getsockname()[1]
        threading.Thread(target=self._accept_loop, daemon=True).start()

    def stop(self):
        self._stop.set()
        for conn in list(self._conns) + [self.srv]:
            try:
                conn.close()
            except OSError:
                pass

    def _accept_loop(self):
        while not self._stop.is_set():
            try:
                conn, _ = self.srv.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            self._conns.append(conn)
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn):
        upstream = None
        try:
            conn.settimeout(15)
            version, count = recv_exact(conn, 2)
            self.greetings.append((version, recv_exact(conn, count)))
            if self.garbage:
                conn.sendall(b"HTTP/1.1 400 Bad Request\r\n\r\n")
                return
            if self.refuse_auth:
                conn.sendall(b"\x05\xff")
                return
            conn.sendall(b"\x05\x00")
            if self.hang_up:
                return
            _version, command, _reserved, atyp = recv_exact(conn, 4)
            if atyp == 1:
                host = socket.inet_ntoa(recv_exact(conn, 4))
            elif atyp == 3:
                host = recv_exact(conn, recv_exact(conn, 1)[0]).decode("ascii")
            elif atyp == 4:
                host = socket.inet_ntop(socket.AF_INET6, recv_exact(conn, 16))
            else:
                return
            port = struct.unpack(">H", recv_exact(conn, 2))[0]
            self.requests.append((command, atyp, host, port))
            target = self.routes.get((host, port))
            if self.reply or target is None:
                conn.sendall(bytes([5, self.reply or 4, 0, 1, 0, 0, 0, 0, 0, 0]))
                return
            upstream = socket.create_connection(target, timeout=10)
            conn.sendall(b"\x05\x00\x00\x01\x00\x00\x00\x00\x00\x00")
            thread = threading.Thread(target=pump, args=(upstream, conn), daemon=True)
            thread.start()
            pump(conn, upstream)
            thread.join(5)
        except (EOFError, OSError):
            pass
        finally:
            for sock in (conn, upstream):
                if sock is not None:
                    try:
                        sock.close()
                    except OSError:
                        pass


class RecordingContext:
    """Stands for ssl.create_default_context(): remembers the host name TLS was asked to verify and hands the
    socket back, so the tunnel carries plain bytes to the fake servers."""

    def __init__(self):
        self.hosts = []

    def wrap_socket(self, sock, server_hostname=None):
        self.hosts.append(server_hostname)
        return sock


@contextlib.contextmanager
def lookups():
    """The names handed to socket.getaddrinfo (the local DNS lookups) while it runs."""
    seen, original = [], socket.getaddrinfo

    def spy(host, *args, **kwargs):
        seen.append(host)
        return original(host, *args, **kwargs)

    with mock.patch.object(socket, "getaddrinfo", spy):
        yield seen


def address(server):
    return ("127.0.0.1", server.srv.getsockname()[1])


class TorCase(test_relay.RelayTestCase):
    def socks(self, routes=None):
        socks = FakeSocks(routes)
        self.addCleanup(socks.stop)
        return socks

    def dead_proxy(self):
        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
        sock.close()  # nothing listens here any more
        return "socks5h://127.0.0.1:%d" % port

    def assert_not_contacted(self, fake):
        self.assertFalse(test_relay.wait_for(lambda: fake.connections > 0, 0.3), "the relay was reached directly")

    def write_config(self, text):
        path = self.config / "revive-market" / "proxy"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    @staticmethod
    def route_lines(err):
        return [line for line in err.splitlines() if line.startswith("revive-market: connecting ")]


class SocksClientTests(TorCase):
    """relay.py itself: parse_proxy, socks5_connect, WebSocket and Relay with proxy=."""

    def relay_through(self, socks, url, **kwargs):
        kwargs.setdefault("timeout", 3)
        session = relay.Relay(url, proxy=socks.url, **kwargs)
        session.connect()
        self.addCleanup(session.close)
        return session

    def test_the_host_name_arrives_as_a_domain_name(self):
        fake = self.fake()
        socks = self.socks({("relay.example", 4443): address(fake)})
        with lookups() as seen:
            session = self.relay_through(socks, "ws://relay.example:4443/path?x=1")
            event = test_relay.make_events(self.secret)[2]
            self.assertEqual(session.publish(event), (True, ""))
            self.assertEqual(session.query([{"kinds": [32267]}]), [event])
        self.assertEqual(socks.greetings, [(5, b"\x00")])  # only the "no authentication" method is offered
        self.assertEqual(socks.requests, [(CONNECT, ATYP_DOMAIN, "relay.example", 4443)])
        self.assertNotIn("relay.example", seen)  # never looked up here
        self.assertEqual(fake.requests[0]["host"], "relay.example:4443")  # the upgrade went to the relay's name

    def test_an_ip_address_in_the_url_is_still_sent_as_a_domain_string(self):
        fake = self.fake()
        socks = self.socks({("127.0.0.1", address(fake)[1]): address(fake)})
        self.relay_through(socks, fake.url)
        self.assertEqual(socks.requests, [(CONNECT, ATYP_DOMAIN, "127.0.0.1", address(fake)[1])])

    def test_default_ports_and_the_wss_tls_runs_over_the_tunnel_with_the_relay_name(self):
        fake = self.fake()
        socks = self.socks({("relay.example", 443): address(fake)})
        context = RecordingContext()
        with mock.patch.object(relay.ssl, "create_default_context", return_value=context) as factory:
            session = self.relay_through(socks, "wss://relay.example")
            self.assertEqual(session.query([{"kinds": [1]}]), [])
        factory.assert_called_once_with()  # the default context: verified chain and host name
        self.assertEqual(context.hosts, ["relay.example"])
        self.assertEqual(socks.requests, [(CONNECT, ATYP_DOMAIN, "relay.example", 443)])

    def test_without_a_proxy_nothing_changes(self):
        fake = self.fake()
        session = relay.Relay(fake.url, timeout=3)
        self.assertIsNone(session.ws.proxy)
        session.connect()
        self.addCleanup(session.close)
        self.assertEqual(session.query([{"kinds": [1]}]), [])
        self.assertEqual(fake.connections, 1)

    def test_an_unreachable_proxy_is_an_error_and_never_a_direct_connection(self):
        fake = self.fake()
        session = relay.Relay(fake.url, timeout=3, proxy=self.dead_proxy())  # the relay itself is reachable
        with self.assertRaises(relay.ProxyError) as caught:
            session.connect()
        self.assertIn("cannot reach the proxy", str(caught.exception))
        self.assert_not_contacted(fake)

    def test_a_proxy_that_is_not_socks5_or_wants_authentication(self):
        fake = self.fake()
        socks = self.socks({("relay.example", 80): address(fake)})
        for switch, text in (("garbage", "not a SOCKS5 proxy"), ("refuse_auth", "authentication"),
                             ("hang_up", "")):  # a hang-up may show as a reset instead: any ProxyError will do
            setattr(socks, switch, True)
            with self.assertRaises(relay.ProxyError) as caught:
                relay.Relay("ws://relay.example", timeout=3, proxy=socks.url).connect()
            self.assertIn(text, str(caught.exception))
            setattr(socks, switch, False)
        self.assert_not_contacted(fake)

    def test_a_refused_target_is_a_plain_relay_error(self):
        socks = self.socks()  # no route: reply 4, host unreachable
        with self.assertRaises(relay.RelayError) as caught:
            relay.Relay("ws://relay.example:80", timeout=3, proxy=socks.url).connect()
        self.assertNotIsInstance(caught.exception, relay.ProxyError)  # another relay may still work
        self.assertIn("relay.example:80", str(caught.exception))
        self.assertIn("host unreachable", str(caught.exception))
        socks.reply = 5
        with self.assertRaises(relay.RelayError) as caught:
            relay.Relay("ws://relay.example:80", timeout=3, proxy=socks.url).connect()
        self.assertIn("connection refused", str(caught.exception))

    def test_a_host_name_the_protocol_cannot_carry_is_refused_before_the_proxy_is_asked(self):
        socks = self.socks()
        with self.assertRaises(relay.RelayError):
            relay.Relay("ws://%s.example" % ("a" * 256), timeout=3, proxy=socks.url).connect()
        self.assertEqual(socks.greetings, [])

    def test_only_socks5h_urls_are_accepted(self):
        for url in ("socks5://127.0.0.1:9050", "http://127.0.0.1:8080", "https://127.0.0.1:8080",
                    "socks4://127.0.0.1:9050", "socks4a://127.0.0.1:9050", "127.0.0.1:9050", "socks5h://",
                    "socks5h://:9050", "socks5h://user:pw@127.0.0.1:9050", "socks5h://127.0.0.1:99999",
                    "socks5h://127.0.0.1:0", "socks5h://127.0.0.1:9050/x", "socks5h://127.0.0.1:9050 ", ""):
            with self.subTest(url=url):
                with self.assertRaises(relay.RelayError):
                    relay.parse_proxy(url)
                with self.assertRaises(relay.RelayError):
                    relay.WebSocket("ws://relay.example", proxy=url)  # refused before any connection
        with self.assertRaises(relay.RelayError) as caught:
            relay.parse_proxy("socks5://127.0.0.1:9050")
        self.assertIn("socks5h://", str(caught.exception))  # and it says what to use instead

    def test_parse_proxy(self):
        self.assertEqual(relay.parse_proxy("socks5h://127.0.0.1:9050"), ("127.0.0.1", 9050))
        self.assertEqual(relay.parse_proxy("socks5h://tor.local"), ("tor.local", 1080))
        self.assertEqual(relay.parse_proxy("SOCKS5H://[::1]:9150/"), ("::1", 9150))


class TorCommandTests(TorCase):
    """revive-market with --proxy, --tor and the proxy file: relays only (install is in TorInstallTests)."""

    URL = "ws://relay.example:4443"

    def setUp(self):
        super().setUp()
        self.fake_relay = self.fake()
        self.events = test_relay.make_events(self.secret)
        self.fake_relay.events.extend(self.events)
        self.proxy = self.socks({("relay.example", 4443): address(self.fake_relay)})

    def go(self, *argv):
        return run(*(argv + ("--timeout", "3")))

    def test_search_through_the_proxy(self):
        with lookups() as seen:
            code, out, err = self.go("--proxy", self.proxy.url, "search", "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertIn(APP, out)
        self.assertEqual(self.proxy.requests, [(CONNECT, ATYP_DOMAIN, "relay.example", 4443)])
        self.assertNotIn("relay.example", seen)
        self.assertEqual(self.route_lines(err), ["revive-market: connecting via %s (the proxy resolves host names)"
                                                 % self.proxy.url])

    def test_publish_and_fetch_through_the_proxy(self):
        self.fake_relay.events.clear()
        path = self.save(self.events)
        code, out, err = self.go("--proxy", self.proxy.url, "publish", path, "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertEqual(sorted(e["id"] for e in self.fake_relay.events), sorted(e["id"] for e in self.events))
        self.assertEqual(out.count("accepted"), 3)
        self.assertEqual(len(self.route_lines(err)), 1)  # said once, however many events
        code, out, err = self.go("--proxy", self.proxy.url, "fetch", APP, "--relay", self.URL, "--json")
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out), self.events)
        self.assertEqual({r[1:] for r in self.proxy.requests}, {(ATYP_DOMAIN, "relay.example", 4443)})
        self.assertGreaterEqual(len(self.proxy.requests), 2)

    def test_reviews_through_the_proxy(self):
        code, out, err = self.go("--proxy", self.proxy.url, "reviews", APP, "--author",
                                 self.events[0]["pubkey"], "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertTrue(self.proxy.requests)
        self.assertTrue(all(r[1:] == (ATYP_DOMAIN, "relay.example", 4443) for r in self.proxy.requests))

    def test_the_options_are_also_accepted_after_the_command(self):
        code, out, err = self.go("search", "--relay", self.URL, "--proxy", self.proxy.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(len(self.proxy.requests), 1)

    def test_direct_says_so_once_and_changes_nothing_else(self):
        code, out, err = self.go("search", "--relay", self.fake_relay.url)
        self.assertEqual(code, 0, err)
        self.assertIn(APP, out)
        self.assertEqual(self.route_lines(err), [])  # direct stays silent, so stderr is unchanged
        self.assertEqual(self.proxy.requests, [])
        self.assertEqual(self.fake_relay.connections, 1)

    def test_offline_commands_say_nothing_about_the_route(self):
        code, out, err = run("key", "new")
        self.assertEqual((code, self.route_lines(err)), (0, []))

    def test_an_unreachable_proxy_is_an_error_and_no_direct_connection_is_tried(self):
        dead = self.dead_proxy()
        direct = self.fake_relay.url
        for argv in (("search", "--relay", direct),
                     ("fetch", APP, "--relay", direct),
                     ("reviews", APP, "--author", self.events[0]["pubkey"], "--relay", direct),
                     ("publish", self.save(self.events), "--relay", direct, "--relay", direct + "/")):
            with self.subTest(command=argv[0]):
                code, out, err = self.go("--proxy", dead, *argv)
                self.assertEqual(code, 1)
                self.assertEqual(out, "")
                self.assertIn("cannot reach the proxy %s" % dead, err)
                self.assertIn("nothing was contacted directly", err)
        self.assert_not_contacted(self.fake_relay)  # the relay was there all the time, and never touched

    def test_a_proxy_that_refuses_one_relay_leaves_the_others(self):
        self.proxy.routes[("other.example", 80)] = address(self.fake_relay)
        del self.proxy.routes[("relay.example", 4443)]
        code, out, err = self.go("--proxy", self.proxy.url, "search", "--relay", self.URL,
                                 "--relay", "ws://other.example:80")
        self.assertEqual(code, 0, err)
        self.assertIn("relay.example:4443: unreachable", err)
        self.assertIn(APP, out)

    def test_socks5_and_http_proxy_urls_are_refused_without_contacting_anything(self):
        for url in ("socks5://127.0.0.1:9050", "http://127.0.0.1:8080", "socks4://127.0.0.1:9050",
                    "127.0.0.1:9050", ""):
            with self.subTest(url=url):
                code, out, err = self.go("--proxy", url, "search", "--relay", self.fake_relay.url)
                self.assertEqual((code, out), (1, ""))
                self.assertIn("socks5h://", err)
                self.assertEqual(self.route_lines(err), [])
        self.assert_not_contacted(self.fake_relay)

    def test_the_proxy_file_is_honoured(self):
        path = self.write_config("# my Tor\n\n%s  # the local daemon\n" % self.proxy.url)
        code, out, err = self.go("search", "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertIn(APP, out)
        self.assertEqual(self.proxy.requests, [(CONNECT, ATYP_DOMAIN, "relay.example", 4443)])
        self.assertEqual(len(self.route_lines(err)), 1)
        self.assertIn("connecting via %s" % self.proxy.url, err)
        path.unlink()  # without the file: direct again
        code, out, err = self.go("search", "--relay", self.fake_relay.url)
        self.assertEqual(self.route_lines(err), [])

    def test_the_flag_overrides_the_proxy_file(self):
        self.write_config(self.dead_proxy() + "\n")
        code, out, err = self.go("--proxy", self.proxy.url, "search", "--relay", self.URL)  # the file is not used
        self.assertEqual(code, 0, err)
        self.assertEqual(len(self.proxy.requests), 1)
        other = self.socks({("relay.example", 4443): address(self.fake_relay)})
        self.write_config(other.url + "\n")
        code, out, err = self.go("--proxy", self.proxy.url, "search", "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertEqual((len(self.proxy.requests), other.requests), (2, []))
        code, out, err = self.go("search", "--relay", self.URL)  # and without the flag the file counts
        self.assertEqual((code, len(other.requests)), (0, 1))

    def test_a_bad_proxy_file_is_refused(self):
        for text in ("socks5://127.0.0.1:9050\n", "http://127.0.0.1:8080\n", "# nothing here\n", "",
                     "%s\n%s\n" % (self.proxy.url, self.proxy.url)):
            with self.subTest(text=text):
                path = self.write_config(text)
                code, out, err = self.go("search", "--relay", self.fake_relay.url)
                self.assertEqual((code, out), (1, ""))
                self.assertIn(str(path), err)
        self.assert_not_contacted(self.fake_relay)
        code, out, err = run("key", "show")  # a broken file does not break the offline commands:
        self.assertEqual(code, 1)
        self.assertIn("no key", err)  # it fails for its own reason

    def test_tor_is_the_local_socks_port_and_the_flags_are_exclusive(self):
        self.assertEqual(market.TOR_PROXY, "socks5h://127.0.0.1:9050")
        self.write_config(self.dead_proxy() + "\n")
        args = market.build_parser().parse_args(["--tor", "search"])
        self.assertEqual(market.resolve_proxy(args), "socks5h://127.0.0.1:9050")  # beats the file
        args = market.build_parser().parse_args(["search", "--tor"])
        self.assertEqual(market.resolve_proxy(args), "socks5h://127.0.0.1:9050")
        args = market.build_parser().parse_args(["--proxy", self.proxy.url, "search"])
        self.assertEqual(market.resolve_proxy(args), self.proxy.url)
        args = market.build_parser().parse_args(["--tor", "--proxy", self.proxy.url, "search"])
        with self.assertRaises(market.MarketError):
            market.resolve_proxy(args)
        code, out, err = self.go("--tor", "--proxy", self.proxy.url, "search", "--relay", self.URL)
        self.assertEqual(code, 1)
        self.assertIn("not both", err)
        self.assertEqual(self.proxy.requests, [])

    def test_tor_goes_through_the_tor_proxy(self):
        with mock.patch.object(market, "TOR_PROXY", self.proxy.url):  # a fake Tor instead of port 9050
            code, out, err = self.go("--tor", "search", "--relay", self.URL)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.proxy.requests, [(CONNECT, ATYP_DOMAIN, "relay.example", 4443)])


class TorInstallTests(TorCase):
    """install: the relays and the APK download both go through the proxy."""

    def setUp(self):
        super().setUp()
        self.tmpdir = self.tmp / "tmp"
        self.tmpdir.mkdir()
        self.record = self.tmp / "record.json"
        stub = self.tmp / "revive-android-stub.py"
        stub.write_text(test_install.STUB, encoding="utf-8")
        for patcher in (
                mock.patch.object(tempfile, "tempdir", str(self.tmpdir)),
                mock.patch.dict(os.environ, {"REVIVE_STUB_RECORD": str(self.record), "REVIVE_STUB_EXIT": "0"}),
                mock.patch.object(market, "revive_android_command", lambda: [sys.executable, str(stub)])):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.http = test_install.ApkServer()
        self.addCleanup(self.http.stop)
        self.payload = os.urandom(4096)
        self.http.serve("/app.apk", self.payload)
        self.fake_relay = self.fake()
        self.proxy = self.socks({("relay.example", 4443): address(self.fake_relay),
                                 ("files.example", 8080): ("127.0.0.1", self.http.port)})
        self.relay_url = "ws://relay.example:4443"

    def publish(self, url="http://files.example:8080/app.apk"):
        self.fake_relay.events.extend(test_install.release_for(self.secret, self.payload, url))

    def install(self, *argv):
        return run(*(argv + ("install", APP, "--relay", self.relay_url, "--timeout", "3")))

    def recorded(self):
        with open(str(self.record), encoding="utf-8") as f:
            return json.load(f)

    def test_install_through_the_proxy(self):
        self.publish()
        with lookups() as seen:
            code, out, err = self.install("--proxy", self.proxy.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.recorded()["sha256"], hashlib.sha256(self.payload).hexdigest())
        self.assertEqual(self.http.requests, ["/app.apk"])
        hosts = {(r[1], r[2], r[3]) for r in self.proxy.requests}
        self.assertEqual(hosts, {(ATYP_DOMAIN, "relay.example", 4443), (ATYP_DOMAIN, "files.example", 8080)})
        self.assertTrue(all(r[0] == CONNECT for r in self.proxy.requests))
        self.assertFalse({"relay.example", "files.example"} & set(seen))  # no local DNS lookup of either
        self.assertEqual(len(self.route_lines(err)), 1)  # relays, trust line and download: said once
        self.assertEqual(os.listdir(str(self.tmpdir)), [])

    def test_install_through_the_proxy_from_the_proxy_file(self):
        self.publish()
        self.write_config(self.proxy.url)
        code, out, err = self.install()
        self.assertEqual(code, 0, err)
        self.assertIn(("files.example", 8080), {(r[2], r[3]) for r in self.proxy.requests})

    def test_an_https_asset_is_verified_against_its_host_name_over_the_tunnel(self):
        self.publish("https://files.example:8080/app.apk")
        context = RecordingContext()
        with mock.patch.object(market.ssl, "create_default_context", return_value=context):
            code, out, err = self.install("--proxy", self.proxy.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(context.hosts, ["files.example"])
        self.assertIn((ATYP_DOMAIN, "files.example", 8080), {(r[1], r[2], r[3]) for r in self.proxy.requests})

    def test_a_redirect_is_followed_through_the_proxy_too(self):
        self.publish()
        self.http.redirect("/app.apk", "http://mirror.example:81/final.apk")
        self.http.serve("/final.apk", self.payload)
        self.proxy.routes[("mirror.example", 81)] = ("127.0.0.1", self.http.port)
        code, out, err = self.install("--proxy", self.proxy.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(self.http.requests, ["/app.apk", "/final.apk"])
        self.assertIn("mirror.example", {r[2] for r in self.proxy.requests})

    def test_the_proxy_refusing_the_asset_host_stops_the_install(self):
        self.publish()
        del self.proxy.routes[("files.example", 8080)]
        code, out, err = self.install("--proxy", self.proxy.url)
        self.assertEqual(code, 1)
        self.assertIn("cannot download", err)
        self.assertIn("files.example:8080", err)
        self.assertEqual(self.http.requests, [])
        self.assertFalse(self.record.exists())
        self.assertEqual(os.listdir(str(self.tmpdir)), [])

    def test_download_with_an_unreachable_proxy_is_an_error_not_a_direct_download(self):
        dead = self.dead_proxy()
        market.use_proxy(dead)
        self.addCleanup(market.use_proxy, None)
        with self.assertRaises(market.MarketError) as caught:
            market.download(self.http.url(), str(self.tmpdir), 1 << 20, 3)  # the server is right there
        self.assertIn("cannot download", str(caught.exception))
        self.assertIn("cannot reach the proxy %s" % dead, str(caught.exception))
        self.assertEqual(self.http.requests, [])
        self.assertEqual(os.listdir(str(self.tmpdir)), [])

    def test_unreachable_proxy_stops_install_before_the_download(self):
        self.publish(self.http.url())
        code, out, err = self.install("--proxy", self.dead_proxy())
        self.assertEqual(code, 1)
        self.assertIn("cannot reach the proxy", err)
        self.assertEqual(self.http.requests, [])
        self.assert_not_contacted(self.fake_relay)

    def test_without_a_proxy_the_download_is_direct_and_says_so(self):
        self.publish(self.http.url())
        code, out, err = run("install", APP, "--relay", self.fake_relay.url, "--timeout", "3")
        self.assertEqual(code, 0, err)
        self.assertEqual(self.http.requests, ["/app.apk"])
        self.assertEqual(self.route_lines(err), [])  # direct is silent: stderr as before
        self.assertEqual(self.proxy.requests, [])


class BuildBundleTests(unittest.TestCase):
    def test_build_sh_has_the_tor_bundle(self):
        text = (REPO / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(text, r"(?m)^    tor\) APP_PKGS\+=,tor ;;")  # the Debian package, nothing else
        self.assertRegex(text, r"unknown APPS bundle: .* dotnet tor\)")


if __name__ == "__main__":
    unittest.main()
