"""Tests for relay.py and revive-market publish/fetch. Run: python tools/market/test_relay.py
Standard library only, no network: every relay here is FakeRelay, a small threaded WebSocket server on 127.0.0.1
written in this file (independently of relay.py, so the client is not tested against itself)."""
import base64
import contextlib
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import shutil
import socket
import ssl
import struct
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True  # the extensionless revive-market would leave a __pycache__ behind
HERE = Path(__file__).resolve().parent


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


nostr = load("nostr", HERE / "nostr.py")
market = load("revive_market", HERE / "revive-market")
relay = market.load_relay()  # the very module revive-market uses, so the exception classes are the same

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
OP_CONT, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG = 0x0, 0x1, 0x2, 0x8, 0x9, 0xA


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = market.main(list(argv))
    return code, out.getvalue(), err.getvalue()


def make_events(secret, version="1.0", created_at=1700000000, name=None):
    """[asset, release, app] for com.example.app, signed by `secret`, without needing an APK."""
    info = {"package": "com.example.app", "version": version, "version_code": 1, "min_sdk": 21,
            "label": "Example App"}
    return market.build_events(secret, info, "ab" * 32, 1234, "app.apk", "https://example.org/app.apk",
                               created_at=created_at, name=name)


def matches(flt, event):
    """The NIP-01 filter rules, written again here for the fake relay."""
    for key, value in flt.items():
        if key == "ids" and event["id"] not in value:
            return False
        if key == "authors" and event["pubkey"] not in value:
            return False
        if key == "kinds" and event["kind"] not in value:
            return False
        if key == "since" and event["created_at"] < value:
            return False
        if key == "until" and event["created_at"] > value:
            return False
        if key.startswith("#") and not any(len(t) > 1 and t[0] == key[1] and t[1] in value for t in event["tags"]):
            return False
    return True


def wait_for(condition, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.01)
    return condition()


class Drop(Exception):
    """The fake relay hangs up."""


class FakeRelay:
    """A WebSocket server speaking just enough NIP-01: stores events, answers OK, serves REQ with filters and
    EOSE. The attributes below are switches for the awkward behaviours the client must survive."""

    def __init__(self):
        self.events = []  # stored events
        self.connections = 0
        self.requests = []  # HTTP upgrade headers, one dict per connection
        self.messages = []  # every JSON message received
        self.client_frames = []  # (opcode, masked, length byte) of every client frame
        self.pongs = []
        self.client_closes = 0
        self.bad_accept = False  # a wrong Sec-WebSocket-Accept
        self.ping = False  # a ping before every reply
        self.fragment = False  # every reply in three frames with a ping between
        self.len_form = None  # None, 16 or 64: force the length encoding of replies
        self.always_send = []  # raw events sent on every REQ whatever the filter (invalid, unrelated)
        self.notice = None  # end a REQ with NOTICE instead of EOSE
        self.closed = None  # end a REQ with CLOSED instead of EOSE
        self.drop = False  # hang up instead of answering
        self.silent = False  # never answer
        self.oversize = False  # answer with a frame header claiming 10 MiB
        self.reject = None  # answer every EVENT with OK false and this message
        self.close_frame = False  # answer a REQ with a close frame
        self._stop = threading.Event()
        self._conns = []
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.srv.settimeout(0.1)
        self.url = "ws://127.0.0.1:%d" % self.srv.getsockname()[1]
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
            self.connections += 1
            self._conns.append(conn)
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    # ------------------------------------------------------------ wire

    @staticmethod
    def _read(conn, n):
        data = b""
        while len(data) < n:
            chunk = conn.recv(n - len(data))
            if not chunk:
                raise Drop()
            data += chunk
        return data

    def _read_frame(self, conn):
        b0, b1 = self._read(conn, 2)
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", self._read(conn, 2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self._read(conn, 8))[0]
        key = self._read(conn, 4) if b1 & 0x80 else None
        payload = self._read(conn, n)
        if key:
            payload = bytes(b ^ key[i % 4] for i, b in enumerate(payload))
        self.client_frames.append((b0 & 0x0F, bool(b1 & 0x80), b1 & 0x7F))
        return bool(b0 & 0x80), b0 & 0x0F, payload

    def _frame(self, conn, opcode, payload, fin=True, form=None):
        n = len(payload)
        first = (0x80 if fin else 0) | opcode
        if form == 64 or (form is None and n >= 1 << 16):
            head = bytes([first, 127]) + struct.pack(">Q", n)
        elif form == 16 or (form is None and n >= 126):
            head = bytes([first, 126]) + struct.pack(">H", n)
        else:
            head = bytes([first, n])
        conn.sendall(head + payload)

    def _send(self, conn, message):
        if self.ping:
            self._frame(conn, OP_PING, b"hello-ping")
        data = json.dumps(message, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        if self.fragment and len(data) >= 3:
            a, b = len(data) // 3, 2 * len(data) // 3
            self._frame(conn, OP_TEXT, data[:a], fin=False)
            self._frame(conn, OP_PING, b"mid")
            self._frame(conn, OP_CONT, data[a:b], fin=False)
            self._frame(conn, OP_CONT, data[b:])
        else:
            self._frame(conn, OP_TEXT, data, form=self.len_form)

    # ------------------------------------------------------------ protocol

    def _serve(self, conn):
        try:
            conn.settimeout(15)
            head = b""
            while b"\r\n\r\n" not in head:
                chunk = conn.recv(4096)
                if not chunk:
                    return
                head += chunk
            headers = {}
            for line in head.decode("latin-1").split("\r\n")[1:]:
                name, _, value = line.partition(":")
                headers[name.strip().lower()] = value.strip()
            self.requests.append(headers)
            accept = base64.b64encode(hashlib.sha1(headers["sec-websocket-key"].encode() + GUID).digest()).decode()
            if self.bad_accept:
                accept = base64.b64encode(b"not the right answer!").decode()
            conn.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                          "Sec-WebSocket-Accept: %s\r\n\r\n" % accept).encode())
            parts = b""
            while True:
                fin, opcode, payload = self._read_frame(conn)
                if opcode == OP_PING:
                    self._frame(conn, OP_PONG, payload)
                elif opcode == OP_PONG:
                    self.pongs.append(payload)
                elif opcode == OP_CLOSE:
                    self.client_closes += 1
                    try:
                        self._frame(conn, OP_CLOSE, payload[:2])
                    except OSError:
                        pass
                    return
                elif opcode in (OP_TEXT, OP_CONT):
                    parts += payload
                    if fin:
                        message, parts = json.loads(parts.decode("utf-8")), b""
                        self.messages.append(message)
                        self._handle(conn, message)
        except (Drop, OSError, ValueError):
            pass
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def _handle(self, conn, message):
        if self.silent:
            return
        if message[0] == "EVENT":
            event = message[1]
            if self.drop:
                raise Drop()
            if self.reject is not None:
                self._send(conn, ["OK", event["id"], False, self.reject])
                return
            problems = nostr.check_event(event)
            if problems:
                self._send(conn, ["OK", event.get("id"), False, "invalid: " + problems[0]])
                return
            if all(e["id"] != event["id"] for e in self.events):
                self.events.append(event)
            self._send(conn, ["OK", event["id"], True, ""])
        elif message[0] == "REQ":
            self._answer_req(conn, message[1], message[2:])

    def _answer_req(self, conn, sub, filters):
        if self.close_frame:
            self._frame(conn, OP_CLOSE, struct.pack(">H", 1001))
            return
        if self.oversize:
            conn.sendall(bytes([0x81, 127]) + struct.pack(">Q", 10 << 20))
            time.sleep(1)
            return
        for event in self.always_send:
            self._send(conn, ["EVENT", sub, event])
        sent = set()
        for flt in filters:
            found = sorted((e for e in self.events if matches(flt, e)), key=lambda e: (-e["created_at"], e["id"]))
            for event in found[:flt["limit"]] if "limit" in flt else found:
                if event["id"] not in sent:
                    sent.add(event["id"])
                    self._send(conn, ["EVENT", sub, event])
        if self.drop:
            raise Drop()
        if self.notice is not None:
            self._send(conn, ["NOTICE", self.notice])
        elif self.closed is not None:
            self._send(conn, ["CLOSED", sub, self.closed])
        else:
            self._send(conn, ["EOSE", sub])


class RelayTestCase(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="revive-relay-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.config = self.tmp / "config"
        patcher = mock.patch.dict(os.environ, {"XDG_CONFIG_HOME": str(self.config)})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.secret = market.new_secret()

    def fake(self):
        fake = FakeRelay()
        self.addCleanup(fake.stop)
        return fake

    def connected(self, fake, **kwargs):
        kwargs.setdefault("timeout", 3)
        session = relay.Relay(fake.url, **kwargs)
        session.connect()
        self.addCleanup(session.close)
        return session

    def save(self, events, name="release.json"):
        path = self.tmp / name
        path.write_text(json.dumps(events), encoding="utf-8")
        return str(path)

    def dead_url(self):
        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
        sock.close()  # nothing listens here any more
        return "ws://127.0.0.1:%d" % port


class WebSocketTests(RelayTestCase):
    def test_handshake_headers_and_fresh_keys(self):
        fake = self.fake()
        self.connected(fake)
        self.connected(fake)
        first, second = fake.requests[:2]
        self.assertEqual(first["upgrade"].lower(), "websocket")
        self.assertEqual(first["sec-websocket-version"], "13")
        self.assertEqual(len(base64.b64decode(first["sec-websocket-key"])), 16)
        self.assertNotEqual(first["sec-websocket-key"], second["sec-websocket-key"])
        self.assertEqual(first["host"], "127.0.0.1:%d" % fake.srv.getsockname()[1])

    def test_wrong_accept_is_refused(self):
        fake = self.fake()
        fake.bad_accept = True
        session = relay.Relay(fake.url, timeout=3)
        with self.assertRaisesRegex(relay.RelayError, "Sec-WebSocket-Accept"):
            session.connect()
        self.assertIsNone(session.ws.sock)  # and the socket is not kept

    def test_client_frames_are_masked(self):
        fake = self.fake()
        session = self.connected(fake)
        event = make_events(self.secret)[2]
        self.assertEqual(session.publish(event), (True, ""))
        session.query([{"ids": [event["id"]]}])
        session.close()
        text_frames = [f for f in fake.client_frames if f[0] == OP_TEXT]
        self.assertEqual(len(text_frames), 3)  # EVENT, REQ, CLOSE
        self.assertTrue(all(masked for _op, masked, _n in fake.client_frames))
        self.assertEqual(fake.messages[0], ["EVENT", event])  # the server unmasked it back to the exact event

    def test_encode_frame_masks_and_picks_the_length_form(self):
        key = b"\x01\x02\x03\x04"
        frame = relay.encode_frame(OP_TEXT, b"hello", key)
        self.assertEqual(frame[:2], bytes([0x81, 0x80 | 5]))
        self.assertEqual(frame[2:6], key)
        self.assertEqual(bytes(b ^ key[i % 4] for i, b in enumerate(frame[6:])), b"hello")
        self.assertNotEqual(frame[6:], b"hello")
        self.assertEqual(relay.encode_frame(OP_TEXT, b"x" * 125, key)[1], 0x80 | 125)
        self.assertEqual(relay.encode_frame(OP_TEXT, b"x" * 126, key)[1], 0x80 | 126)
        self.assertEqual(relay.encode_frame(OP_TEXT, b"x" * 65535, key)[1], 0x80 | 126)
        self.assertEqual(relay.encode_frame(OP_TEXT, b"x" * 65536, key)[1], 0x80 | 127)

    def test_client_sends_16_and_64_bit_lengths(self):
        fake = self.fake()
        session = self.connected(fake)
        small = make_events(self.secret)[2]
        big = nostr.sign_event(self.secret, 1, [], "x" * 70000)  # the EVENT message is over 65535 bytes
        self.assertTrue(session.publish(small)[0])
        self.assertTrue(session.publish(big)[0])
        forms = [n for op, _m, n in fake.client_frames if op == OP_TEXT]
        self.assertEqual(forms, [126, 127])
        self.assertEqual([e["id"] for e in fake.events], [small["id"], big["id"]])  # arrived intact

    def test_server_16_and_64_bit_length_frames(self):
        fake = self.fake()
        event = make_events(self.secret)[2]
        fake.events.append(event)
        for form in (16, 64):
            fake.len_form = form
            session = self.connected(fake)
            self.assertEqual(session.query([{"ids": [event["id"]]}]), [event])
            self.assertEqual(session.ended, "eose")
        big = nostr.sign_event(self.secret, 1, [], "y" * 70000)  # a natural 64-bit length frame
        fake.events.append(big)
        fake.len_form = None
        self.assertEqual(self.connected(fake).query([{"ids": [big["id"]]}]), [big])

    def test_ping_is_answered_with_pong(self):
        fake = self.fake()
        fake.ping = True
        session = self.connected(fake)
        self.assertTrue(session.publish(make_events(self.secret)[2])[0])
        self.assertTrue(wait_for(lambda: fake.pongs))
        self.assertEqual(fake.pongs[0], b"hello-ping")  # the payload is echoed

    def test_fragmented_message_is_reassembled(self):
        fake = self.fake()
        fake.fragment = True
        events = make_events(self.secret)
        fake.events.extend(events)
        session = self.connected(fake)
        got = session.query([{"authors": [events[0]["pubkey"]]}])
        self.assertEqual(sorted(e["id"] for e in got), sorted(e["id"] for e in events))
        self.assertEqual(session.ended, "eose")
        self.assertTrue(wait_for(lambda: b"mid" in fake.pongs))  # the ping between the fragments was answered too
        self.assertEqual(session.dropped, 0)

    def test_oversized_frame_is_refused_before_it_is_read(self):
        fake = self.fake()
        fake.oversize = True
        session = self.connected(fake)
        started = time.monotonic()
        self.assertEqual(session.query([{"kinds": [1]}]), [])
        self.assertLess(time.monotonic() - started, 0.9)  # refused on the header: nothing waited for 10 MiB
        self.assertEqual(session.ended, "dropped")
        self.assertIn("over the limit", session.notice)
        self.assertEqual(relay.MAX_FRAME, 4 << 20)
        # a legal frame that is over a smaller, configured limit is refused the same way
        fake2 = self.fake()
        big = nostr.sign_event(self.secret, 1, [], "z" * 5000)
        fake2.events.append(big)
        small = self.connected(fake2, max_frame=1000)
        self.assertEqual(small.query([{"ids": [big["id"]]}]), [])
        self.assertEqual(small.ended, "dropped")

    def test_close_handshake(self):
        fake = self.fake()
        session = self.connected(fake)
        session.close()
        self.assertTrue(wait_for(lambda: fake.client_closes == 1))
        self.assertIsNone(session.ws.sock)
        session.close()  # closing twice is harmless
        other = self.fake()
        other.close_frame = True  # the relay closes first: the client answers with a close frame
        session = self.connected(other)
        session.query([{"kinds": [1]}])
        self.assertEqual(session.ended, "dropped")
        self.assertTrue(wait_for(lambda: other.client_closes == 1))

    def test_timeout_on_a_silent_relay(self):
        fake = self.fake()
        fake.silent = True
        session = self.connected(fake, timeout=0.4)
        started = time.monotonic()
        self.assertEqual(session.query([{"kinds": [1]}]), [])
        self.assertEqual(session.ended, "timeout")
        self.assertLess(time.monotonic() - started, 3)
        # a timed-out connection may be mid-frame, so it is dropped: reusing it fails cleanly
        with self.assertRaisesRegex(relay.RelayError, "the connection is closed"):
            session.publish(make_events(self.secret)[2])
        fresh = self.connected(fake, timeout=0.4)
        with self.assertRaises(relay.RelayTimeout):  # a publish nobody answers times out
            fresh.publish(make_events(self.secret)[2])
        with self.assertRaisesRegex(relay.RelayError, "the connection is closed"):
            fresh.publish(make_events(self.secret)[2])

    def test_timeout_during_the_handshake(self):
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)  # accepts the TCP connection (the backlog) and never answers
        self.addCleanup(listener.close)
        session = relay.Relay("ws://127.0.0.1:%d" % listener.getsockname()[1], timeout=0.4)
        started = time.monotonic()
        with self.assertRaises(relay.RelayTimeout):
            session.connect()
        self.assertLess(time.monotonic() - started, 3)

    def test_unreachable_relay(self):
        with self.assertRaisesRegex(relay.RelayError, "cannot connect"):
            relay.Relay(self.dead_url(), timeout=3).connect()

    def test_urls(self):
        self.assertEqual(relay.parse_url("wss://nos.lol"), (True, "nos.lol", 443, "/"))
        self.assertEqual(relay.parse_url("ws://127.0.0.1:7777/x?y=1"), (False, "127.0.0.1", 7777, "/x?y=1"))
        for bad in ("https://nos.lol", "nos.lol", "wss://", "ws://a b", "wss://host:notaport", ""):
            with self.assertRaises(relay.RelayError, msg=bad):
                relay.parse_url(bad)

    def test_wss_always_verifies_the_certificate(self):
        fake = self.fake()
        port = fake.srv.getsockname()[1]
        context = mock.Mock()
        context.wrap_socket.side_effect = ssl.SSLCertVerificationError("certificate verify failed")
        with mock.patch.object(ssl, "create_default_context", return_value=context) as create:
            with self.assertRaisesRegex(relay.RelayError, "TLS handshake failed"):
                relay.Relay("wss://127.0.0.1:%d" % port, timeout=3).connect()
        create.assert_called_once_with()  # the default context: verification on, host name checked
        self.assertEqual(context.wrap_socket.call_args[1]["server_hostname"], "127.0.0.1")
        source = (HERE / "relay.py").read_text(encoding="utf-8")
        for forbidden in ("CERT_NONE", "check_hostname = False", "_create_unverified_context"):
            self.assertNotIn(forbidden, source)


class QueryTests(RelayTestCase):
    def test_publish_ok_and_rejection(self):
        fake = self.fake()
        event = make_events(self.secret)[2]
        session = self.connected(fake)
        self.assertEqual(session.publish(event), (True, ""))
        self.assertEqual(fake.events, [event])
        fake.reject = "blocked: not on the allow list"
        self.assertEqual(session.publish(event), (False, "blocked: not on the allow list"))

    def test_filters_and_limit(self):
        fake = self.fake()
        old = make_events(self.secret, "1.0", 1000)
        new = make_events(self.secret, "1.1", 2000)
        fake.events.extend(old + new)
        session = self.connected(fake)
        got = session.query([{"kinds": [30063], "#i": ["com.example.app"], "limit": 1}])
        self.assertEqual([e["id"] for e in got], [new[1]["id"]])  # the newest one
        self.assertEqual(session.query([{"kinds": [32267], "#d": ["com.other"]}]), [])
        self.assertEqual(len(session.query([{"kinds": [3063], "since": 1500}])), 1)

    def test_invalid_events_from_the_relay_are_dropped_and_counted(self):
        fake = self.fake()
        good = make_events(self.secret)
        fake.events.extend(good)
        tampered = dict(good[2], content="buy my coin")  # id no longer matches
        forged = dict(good[2], sig=good[0]["sig"])  # a signature of another event
        other = nostr.sign_event(market.new_secret(), 1, [], "valid, but not what was asked for")
        junk = {"id": "nope"}
        fake.always_send = [tampered, forged, other, junk]
        session = self.connected(fake)
        got = session.query([{"authors": [good[0]["pubkey"]], "kinds": [32267]}])
        self.assertEqual(got, [good[2]])
        self.assertEqual(session.dropped, 4)
        self.assertEqual(session.ended, "eose")
        session.query([{"authors": [good[0]["pubkey"]], "kinds": [32267]}])
        self.assertEqual(session.dropped, 8)  # the count adds up

    def test_notice_closed_and_dropped_connection_end_the_query(self):
        fake = self.fake()
        event = make_events(self.secret)[2]
        fake.events.append(event)
        flt = [{"ids": [event["id"]]}]
        fake.notice = "rate limited"
        session = self.connected(fake)
        self.assertEqual(session.query(flt), [event])
        self.assertEqual((session.ended, session.notice), ("notice", "rate limited"))
        fake.notice, fake.closed = None, "auth-required: sign in"
        session = self.connected(fake)
        self.assertEqual(session.query(flt), [event])
        self.assertEqual((session.ended, session.notice), ("closed", "auth-required: sign in"))
        fake.closed, fake.drop = None, True
        session = self.connected(fake)
        self.assertEqual(session.query(flt), [event])  # what came before the hang-up is kept
        self.assertEqual(session.ended, "dropped")

    def test_publish_on_a_dropped_connection(self):
        fake = self.fake()
        fake.drop = True
        session = self.connected(fake)
        with self.assertRaises(relay.RelayError):
            session.publish(make_events(self.secret)[2])

    def test_query_sends_close_afterwards(self):
        fake = self.fake()
        session = self.connected(fake)
        session.query([{"kinds": [1]}])
        self.assertTrue(wait_for(lambda: len(fake.messages) == 2))
        req, close = fake.messages
        self.assertEqual((req[0], close[0], close[1]), ("REQ", "CLOSE", req[1]))
        self.assertEqual(req[2:], [{"kinds": [1]}])


class CommandTests(RelayTestCase):
    def test_publish_then_fetch_then_verify(self):
        fake = self.fake()
        events = make_events(self.secret, name="Example")
        path = self.save(events)
        code, out, err = run("publish", path, "--relay", fake.url)
        self.assertEqual((code, err), (0, ""))
        self.assertEqual(out.count("accepted"), 3)
        self.assertEqual({e["id"] for e in fake.events}, {e["id"] for e in events})
        target = str(self.tmp / "fetched.json")
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "-o", target)
        self.assertEqual(code, 0, err)
        self.assertEqual(run("verify", target)[0], 0)  # verify accepts what fetch wrote
        with open(target, encoding="utf-8") as f:
            fetched = json.load(f)
        self.assertEqual(fetched, events)  # same events, same order: asset, release, app
        code, out, _ = run("fetch", "com.example.app", "--relay", fake.url)  # to stdout
        self.assertEqual((code, json.loads(out)), (0, events))

    def test_fetch_takes_the_newest_release_of_an_author(self):
        fake = self.fake()
        old = make_events(self.secret, "1.0", 1000)
        new = make_events(self.secret, "1.1", 2000)
        fake.events.extend(old + new)
        target = str(self.tmp / "fetched.json")
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url, "-o", target)
        self.assertEqual(code, 0, err)
        with open(target, encoding="utf-8") as f:
            fetched = json.load(f)
        self.assertEqual(fetched, new)
        self.assertEqual(market.tag_values(fetched[1], "version"), ["1.1"])

    def test_publish_refuses_a_file_that_fails_verify(self):
        fake = self.fake()
        events = make_events(self.secret)
        events[2]["content"] = "buy my coin"
        code, out, err = run("publish", self.save(events), "--relay", fake.url)
        self.assertEqual(code, 1)
        self.assertIn("FAIL:", err)
        self.assertIn("refusing", err)
        self.assertEqual((fake.connections, fake.events), (0, []))  # nothing was even contacted
        self.assertEqual(run("publish", str(self.tmp / "missing.json"), "--relay", fake.url)[0], 1)

    def test_publish_reports_each_relay(self):
        good, rejecting, dead = self.fake(), self.fake(), self.dead_url()
        rejecting.reject = "blocked: no"
        path = self.save(make_events(self.secret))
        code, out, _ = run("publish", path, "--relay", good.url, "--relay", rejecting.url, "--relay", dead,
                           "--timeout", "3")
        self.assertEqual(code, 0)  # one relay took all three events
        lines = out.splitlines()
        self.assertEqual(len(lines), 9)  # a line per relay and event
        self.assertEqual([ln.split()[1] for ln in lines if ln.startswith(good.url)], ["asset", "release", "app"])
        self.assertEqual(sum(ln.endswith("accepted") for ln in lines if ln.startswith(good.url)), 3)
        self.assertEqual(sum(ln.endswith("rejected: blocked: no") for ln in lines if ln.startswith(rejecting.url)), 3)
        self.assertEqual(sum("unreachable" in ln for ln in lines if ln.startswith(dead)), 3)
        code, out, _ = run("publish", path, "--relay", rejecting.url, "--relay", dead, "--timeout", "3")
        self.assertEqual(code, 1)  # nobody accepted everything
        partial = self.fake()
        partial.reject = None
        original = partial._handle

        def refuse_the_app(conn, message):  # accepts asset and release, refuses the app event
            if message[0] == "EVENT" and message[1]["kind"] == 32267:
                partial._send(conn, ["OK", message[1]["id"], False, "restricted: app"])
            else:
                original(conn, message)

        partial._handle = refuse_the_app
        code, out, _ = run("publish", path, "--relay", partial.url)
        self.assertEqual(code, 1)  # accepted two of three is not "accepted every event"
        self.assertIn("restricted: app", out)

    def test_two_authors_are_never_picked_silently(self):
        fake = self.fake()
        mine, theirs = make_events(self.secret, "1.0", name="Example"), make_events(market.new_secret(), "2.0",
                                                                                    name="Example fork")
        fake.events.extend(mine + theirs)
        target = str(self.tmp / "fetched.json")
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "-o", target)
        self.assertEqual(code, 1)
        self.assertFalse(os.path.exists(target))
        self.assertIn("--author", err)
        for events, version, name in ((mine, "1.0", "Example"), (theirs, "2.0", "Example fork")):
            self.assertIn(nostr.npub_encode(bytes.fromhex(events[0]["pubkey"])), out)  # both are listed
            self.assertIn(version, out)
            self.assertIn(name, out)
        code, out, _ = run("fetch", "com.example.app", "--relay", fake.url)  # stdout stays empty of JSON
        self.assertEqual(code, 1)
        self.assertNotIn('"sig"', out)

    def test_author_selects_one(self):
        fake = self.fake()
        mine, theirs = make_events(self.secret, "1.0"), make_events(market.new_secret(), "2.0")
        fake.events.extend(mine + theirs)
        for events, how in ((mine, nostr.npub_encode(bytes.fromhex(mine[0]["pubkey"]))),
                            (theirs, theirs[0]["pubkey"]), (theirs, theirs[0]["pubkey"].upper())):
            target = str(self.tmp / "fetched.json")
            code, _, err = run("fetch", "com.example.app", "--relay", fake.url, "--author", how, "-o", target)
            self.assertEqual(code, 0, err)
            with open(target, encoding="utf-8") as f:
                self.assertEqual(json.load(f), events)
        asked = [m for m in fake.messages if m[0] == "REQ"]
        self.assertTrue(all("authors" in flt for m in asked[-6:] for flt in m[2:]))  # the relay is asked for it
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url, "--author", "npub1nonsense")
        self.assertEqual(code, 1)
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url, "--author", "ab" * 32)
        self.assertEqual(code, 1)
        self.assertIn("no relay has", err)

    def test_fetch_with_nothing_found_or_nothing_reachable(self):
        fake = self.fake()
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url)
        self.assertEqual(code, 1)
        self.assertIn("no relay has com.example.app", err)
        code, _, err = run("fetch", "com.example.app", "--relay", self.dead_url(), "--timeout", "3")
        self.assertEqual(code, 1)
        self.assertIn("no relay could be reached", err)

    def test_fetch_fails_without_the_asset(self):
        fake = self.fake()
        fake.events.extend(make_events(self.secret)[1:])  # release and app, but the asset was never published
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url)
        self.assertEqual(code, 1)
        self.assertIn("found 0", err)

    def test_fetch_ignores_events_the_relay_should_not_have_sent(self):
        fake = self.fake()
        events = make_events(self.secret)
        tampered = dict(events[1], tags=events[1]["tags"] + [["e", "00" * 32]])  # id no longer matches
        fake.events.extend([events[0], events[2]])
        fake.always_send = [tampered]
        code, _, err = run("fetch", "com.example.app", "--relay", fake.url)
        self.assertEqual(code, 1)  # the real release is not there, the tampered one never counted
        self.assertIn("dropped 1 invalid", err)

    # ------------------------------------------------------------ relay list

    def write_relays(self, text):
        self.config.joinpath("revive-market").mkdir(parents=True, exist_ok=True)
        (self.config / "revive-market" / "relays").write_text(text, encoding="utf-8")

    def test_relay_list_precedence(self):
        self.assertEqual(market.relay_list([]), ["wss://relay.zapstore.dev", "wss://relay.damus.io", "wss://nos.lol"])
        self.write_relays("# my relays\n\nwss://one.example  # the first\n  ws://127.0.0.1:1/x \nwss://one.example\n")
        self.assertEqual(market.relay_list([]), ["wss://one.example", "ws://127.0.0.1:1/x"])  # file beats defaults
        self.assertEqual(market.relay_list(["wss://flag.example"]), ["wss://flag.example"])  # flag beats file
        self.write_relays("# nothing\n")
        with self.assertRaises(market.MarketError):  # an empty file is not silently replaced by the defaults
            market.relay_list([])
        self.write_relays("https://not-a-relay\n")
        with self.assertRaises(market.MarketError):
            market.relay_list([])
        with self.assertRaises(market.MarketError):
            market.relay_list(["nos.lol"])

    def test_only_the_listed_relays_are_contacted(self):
        flagged, from_file = self.fake(), self.fake()
        events = make_events(self.secret)
        flagged.events.extend(events)
        from_file.events.extend(events)
        self.write_relays("# from the file\n%s\n" % from_file.url)
        self.assertEqual(run("fetch", "com.example.app", "--relay", flagged.url)[0], 0)
        self.assertEqual((flagged.connections > 0, from_file.connections), (True, 0))  # flag wins
        flagged.connections = 0
        self.assertEqual(run("fetch", "com.example.app")[0], 0)
        self.assertEqual((flagged.connections, from_file.connections > 0), (0, True))  # then the file
        self.assertEqual(run("publish", self.save(events))[0], 0)
        self.assertEqual(flagged.connections, 0)
        (self.config / "revive-market" / "relays").unlink()
        tried = []

        class Unreachable:
            def __init__(self, url, timeout=10):
                tried.append(url)
                self.url = url

            def connect(self):
                raise relay.RelayError("offline")

            def close(self):
                pass

        with mock.patch.object(relay, "Relay", Unreachable):
            code, _, err = run("fetch", "com.example.app")
            self.assertEqual(run("publish", self.save(events))[0], 1)
        self.assertEqual(code, 1)
        defaults = ["wss://relay.zapstore.dev", "wss://relay.damus.io", "wss://nos.lol"]
        self.assertEqual(tried, defaults * 2)  # the three defaults, nothing else, and nothing real was contacted
        self.assertEqual((flagged.connections, from_file.connections > 0), (0, True))


if __name__ == "__main__":
    unittest.main()
