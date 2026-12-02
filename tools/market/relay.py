"""relay.py: a minimal Nostr relay client for revive-market. Python 3 standard library only.

Two layers, both small enough to read in one sitting:

  WebSocket  RFC 6455 client over socket + ssl: ws:// and wss:// (wss always verifies the certificate with
             ssl.create_default_context(); there is no switch to turn that off), the HTTP upgrade handshake
             with a random Sec-WebSocket-Key and a check of Sec-WebSocket-Accept, masked client frames, text
             frames with 7/16/64-bit lengths, continuation frames, ping answered with pong, the close
             handshake, one deadline per operation, and a limit on the size of a frame.
  Relay      NIP-01 on top: publish(event) -> (accepted, message); query(filters) -> events.
             Every event a relay sends is run through nostr.check_event (id and signature) and must match one
             of the filters that were asked for. Anything else is dropped and counted in `Relay.dropped`.
             A relay is never trusted: it can withhold events, but it cannot make us accept a forged one.
  SOCKS5     Optional, `proxy="socks5h://host:port"` on WebSocket and Relay (RFC 1928, no authentication only):
             the relay's host name goes to the proxy as a domain name (ATYP 3), so the proxy resolves it and this
             machine never does; wss:// then runs TLS to that host name over the tunnel with the default verified
             context. Any other proxy URL is refused, and a proxy that cannot be used is an error, never a reason
             to connect directly. Without a proxy nothing changes.

See docs/MARKET.md.
"""
import base64
import hashlib
import importlib.util
import json
import os
import socket
import ssl
import struct
import sys
import time
from pathlib import Path
from urllib.parse import urlsplit

HERE = Path(__file__).resolve().parent
SYSTEM_NOSTR = "/usr/lib/revive/nostr.py"  # installed next to revive-android by build.sh

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"  # RFC 6455 section 1.3
MAX_FRAME = 4 << 20  # refuse a frame (or a message made of frames) over 4 MiB; Nostr events are a few KB
MAX_HANDSHAKE = 16 << 10  # refuse an HTTP upgrade response header over 16 KiB
DEFAULT_TIMEOUT = 10.0  # seconds per operation (connect, handshake, publish, query)
MAX_EVENTS = 5000  # a query stops (and says so) after this many valid events

OP_CONT, OP_TEXT, OP_BINARY, OP_CLOSE, OP_PING, OP_PONG = 0x0, 0x1, 0x2, 0x8, 0x9, 0xA


class RelayError(Exception):
    """A relay or connection problem, with a message fit to show the user."""


class RelayTimeout(RelayError):
    """The operation did not finish within its time limit."""


class ProxyError(RelayError):
    """The SOCKS5 proxy cannot be used (unreachable, not SOCKS5, wants authentication): the same for every relay."""


def _load_nostr():
    module = sys.modules.get("nostr")
    if module is not None and hasattr(module, "check_event"):
        return module
    for path in (HERE / "nostr.py", SYSTEM_NOSTR):
        if os.path.isfile(str(path)):
            spec = importlib.util.spec_from_file_location("nostr", str(path))
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            return module
    raise ImportError("nostr.py not found next to relay.py or at %s" % SYSTEM_NOSTR)


nostr = _load_nostr()


# ---------------------------------------------------------------- URLs

def parse_url(url):
    """(secure, host, port, path) of a ws:// or wss:// URL; RelayError for anything else."""
    if not isinstance(url, str) or any(ord(c) <= 0x20 or ord(c) == 0x7F for c in url):
        raise RelayError("bad relay URL %r" % (url,))
    try:
        parts = urlsplit(url)
        host, port = parts.hostname, parts.port
    except ValueError as e:
        raise RelayError("bad relay URL %r: %s" % (url, e))
    if parts.scheme not in ("ws", "wss") or not host:
        raise RelayError("a relay URL must look like wss://host or ws://host, not %r" % url)
    secure = parts.scheme == "wss"
    path = parts.path or "/"
    if parts.query:
        path += "?" + parts.query
    return secure, host, port or (443 if secure else 80), path


# ---------------------------------------------------------------- SOCKS5 (RFC 1928)

SOCKS_REPLIES = {1: "general SOCKS server failure", 2: "connection not allowed by ruleset",
                 3: "network unreachable", 4: "host unreachable", 5: "connection refused",
                 6: "TTL expired", 7: "command not supported", 8: "address type not supported"}


def parse_proxy(url):
    """(host, port) of a "socks5h://host:port" proxy URL (port 1080 when left out); RelayError for anything else.
    Only socks5h is accepted: with socks5:// the client would look the relay's name up itself, and an http://
    proxy is not SOCKS. No user name or password: only the "no authentication" method is spoken."""
    if not isinstance(url, str) or any(ord(c) <= 0x20 or ord(c) == 0x7F for c in url):
        raise RelayError("bad proxy URL %r" % (url,))
    try:
        parts = urlsplit(url)
        host, port = parts.hostname, parts.port
    except ValueError as e:
        raise RelayError("bad proxy URL %r: %s" % (url, e))
    if parts.scheme != "socks5h":
        hint = ""
        if parts.scheme == "socks5":
            hint = " (socks5:// looks host names up on this machine; socks5h:// lets the proxy do it)"
        raise RelayError("a proxy URL must look like socks5h://host:port, not %r%s" % (url, hint))
    if (not host or port == 0 or parts.username is not None or parts.password is not None
            or parts.path not in ("", "/") or parts.query or parts.fragment):
        raise RelayError("a proxy URL must look like socks5h://host:port (no user name, password or path), "
                         "not %r" % url)
    return host, port or 1080


def socks5_connect(proxy, host, port, timeout=DEFAULT_TIMEOUT):
    """A socket connected to host:port through the SOCKS5 proxy `proxy` (a socks5h:// URL), method "no
    authentication" only. `host` always goes to the proxy as a domain name (ATYP 3), never as an address looked
    up here: the proxy resolves it. ProxyError when the proxy cannot be reached or does not speak SOCKS5, plain
    RelayError when it refuses this one target. There is no fallback to a direct connection."""
    proxy_host, proxy_port = parse_proxy(proxy)
    try:
        name = host.encode("ascii") if host.isascii() else host.encode("idna")
    except UnicodeError:
        raise RelayError("cannot send the host name %r to the proxy" % host)
    if not 1 <= len(name) <= 255 or not 0 < port < 65536:
        raise RelayError("cannot ask the proxy for %r port %r" % (host, port))
    deadline = time.monotonic() + timeout

    def left():
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RelayTimeout("the proxy did not answer within %g s" % timeout)
        return remaining

    try:
        sock = socket.create_connection((proxy_host, proxy_port), timeout=timeout)
    except OSError as e:  # includes the timeout
        raise ProxyError("cannot reach the proxy %s: %s" % (proxy, e))

    def send(data):
        sock.settimeout(left())
        try:
            sock.sendall(data)
        except socket.timeout:
            raise ProxyError("the proxy %s did not take the request within %g s" % (proxy, timeout))
        except OSError as e:
            raise ProxyError("proxy connection error: %s" % e)

    def read(n):
        data = b""
        while len(data) < n:
            sock.settimeout(left())
            try:
                chunk = sock.recv(n - len(data))
            except socket.timeout:
                raise RelayTimeout("the proxy did not answer within %g s" % timeout)
            except OSError as e:
                raise ProxyError("proxy connection error: %s" % e)
            if not chunk:
                raise ProxyError("the proxy %s closed the connection" % proxy)
            data += chunk
        return data

    try:
        send(b"\x05\x01\x00")  # version 5, one method: 0 = no authentication
        try:
            version, method = read(2)
        except RelayTimeout:  # silent at the greeting: the proxy itself is unusable, for every relay alike
            raise ProxyError("the proxy %s did not answer the SOCKS5 greeting within %g s" % (proxy, timeout))
        if version != 5:
            raise ProxyError("%s is not a SOCKS5 proxy" % proxy)
        if method != 0:
            raise ProxyError("the proxy %s wants authentication, which is not supported" % proxy)
        send(b"\x05\x01\x00\x03" + bytes([len(name)]) + name + struct.pack(">H", port))  # CONNECT, ATYP 3
        version, reply, _reserved, atyp = read(4)
        if version != 5:
            raise ProxyError("%s is not a SOCKS5 proxy" % proxy)
        if reply != 0:
            raise RelayError("the proxy could not connect to %s:%d: %s" % (
                host, port, SOCKS_REPLIES.get(reply, "error 0x%02x" % reply)))
        if atyp == 1:
            read(4 + 2)
        elif atyp == 4:
            read(16 + 2)
        elif atyp == 3:
            read(read(1)[0] + 2)
        else:
            raise ProxyError("the proxy %s sent an address type %d it should not" % (proxy, atyp))
    except BaseException:
        sock.close()
        raise
    sock.settimeout(timeout)  # as a direct socket.create_connection leaves it
    return sock


# ---------------------------------------------------------------- WebSocket (RFC 6455)

def _xor_mask(data, key):
    """`data` XOR the 4-byte `key` repeated, without a Python loop per byte."""
    n = len(data)
    if not n:
        return b""
    stream = (key * (n // 4 + 1))[:n]
    return (int.from_bytes(data, "big") ^ int.from_bytes(stream, "big")).to_bytes(n, "big")


def encode_frame(opcode, payload, mask_key=None):
    """One final client frame. Client frames are always masked (RFC 6455 section 5.3)."""
    mask_key = os.urandom(4) if mask_key is None else mask_key
    n = len(payload)
    if n < 126:
        head = struct.pack(">BB", 0x80 | opcode, 0x80 | n)
    elif n < 1 << 16:
        head = struct.pack(">BBH", 0x80 | opcode, 0x80 | 126, n)
    else:
        head = struct.pack(">BBQ", 0x80 | opcode, 0x80 | 127, n)
    return head + mask_key + _xor_mask(payload, mask_key)


class WebSocket:
    """A client connection. Every operation runs against one deadline (`timeout` seconds from its start)."""

    def __init__(self, url, timeout=DEFAULT_TIMEOUT, max_frame=MAX_FRAME, proxy=None):
        self.url = url
        self.timeout = timeout
        self.max_frame = max_frame
        self.secure, self.host, self.port, self.path = parse_url(url)
        if proxy is not None:
            parse_proxy(proxy)  # refused here, before anything is contacted
        self.proxy = proxy  # a socks5h:// URL, or None for a direct connection
        self.sock = None
        self._buf = bytearray()
        self._deadline = None
        self._close_sent = False

    # ------------------------------------------------------------ plumbing

    def _remaining(self):
        left = self._deadline - time.monotonic()
        if left <= 0:
            raise RelayTimeout("timed out after %g s" % self.timeout)
        return left

    def _recv_some(self):
        if self.sock is None:
            raise RelayError("the connection is closed")
        self.sock.settimeout(self._remaining())
        try:
            chunk = self.sock.recv(65536)
        except socket.timeout:
            raise RelayTimeout("timed out after %g s" % self.timeout)
        except OSError as e:  # includes ssl.SSLError and connection resets
            raise RelayError("connection error: %s" % e)
        if not chunk:
            raise RelayError("the relay closed the connection")
        self._buf += chunk

    def _read_exact(self, n):
        while len(self._buf) < n:
            self._recv_some()
        data = bytes(self._buf[:n])
        del self._buf[:n]
        return data

    def _send_raw(self, data):
        if self.sock is None:
            raise RelayError("the connection is closed")
        self.sock.settimeout(self._remaining())
        try:
            self.sock.sendall(data)
        except socket.timeout:
            raise RelayTimeout("timed out after %g s" % self.timeout)
        except OSError as e:
            raise RelayError("connection error: %s" % e)

    def _shutdown(self):
        sock, self.sock = self.sock, None
        if sock is not None:
            try:
                sock.close()
            except OSError:
                pass

    def _arm(self, deadline=None):
        self._deadline = time.monotonic() + self.timeout if deadline is None else deadline

    # ------------------------------------------------------------ handshake

    def connect(self):
        self._arm()
        if self.proxy is not None:
            # through the proxy only: it resolves the host name, and a proxy that cannot be used is an error,
            # never a reason to connect directly
            raw = socks5_connect(self.proxy, self.host, self.port, self.timeout)
        else:
            try:
                raw = socket.create_connection((self.host, self.port), timeout=self.timeout)
            except socket.timeout:
                raise RelayTimeout("cannot connect: timed out after %g s" % self.timeout)
            except OSError as e:
                raise RelayError("cannot connect: %s" % e)
        if self.secure:
            context = ssl.create_default_context()  # verifies the certificate chain and the host name
            try:
                self.sock = context.wrap_socket(raw, server_hostname=self.host)
            except socket.timeout:
                raw.close()
                raise RelayTimeout("TLS handshake timed out after %g s" % self.timeout)
            except OSError as e:  # ssl.SSLError, including certificate verification failures
                raw.close()
                raise RelayError("TLS handshake failed: %s" % e)
        else:
            self.sock = raw
        try:
            self._handshake()
        except RelayError:
            self._shutdown()
            raise

    def _handshake(self):
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        host = "[%s]" % self.host if ":" in self.host else self.host
        if self.port != (443 if self.secure else 80):
            host += ":%d" % self.port
        request = ("GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (self.path, host, key))
        self._send_raw(request.encode("ascii"))
        while b"\r\n\r\n" not in self._buf:
            if len(self._buf) > MAX_HANDSHAKE:
                raise RelayError("handshake refused: the response header is too long")
            self._recv_some()
        end = self._buf.index(b"\r\n\r\n")
        head = bytes(self._buf[:end]).decode("latin-1")
        del self._buf[:end + 4]
        lines = head.split("\r\n")
        status = lines[0].split(" ", 2)
        if len(status) < 2 or not status[0].startswith("HTTP/1.") or status[1] != "101":
            raise RelayError("handshake refused: the relay answered %r, not 101 Switching Protocols" % lines[0][:80])
        headers = {}
        for line in lines[1:]:
            name, sep, value = line.partition(":")
            if sep:
                name = name.strip().lower()
                headers[name] = (headers[name] + "," if name in headers else "") + value.strip()
        if headers.get("upgrade", "").lower() != "websocket":
            raise RelayError("handshake refused: no 'Upgrade: websocket' in the response")
        if "upgrade" not in [t.strip().lower() for t in headers.get("connection", "").split(",")]:
            raise RelayError("handshake refused: no 'Connection: Upgrade' in the response")
        expected = base64.b64encode(hashlib.sha1(key.encode("ascii") + GUID).digest()).decode("ascii")
        if headers.get("sec-websocket-accept") != expected:
            raise RelayError("handshake refused: wrong Sec-WebSocket-Accept (not a WebSocket server?)")

    # ------------------------------------------------------------ frames

    def _read_frame(self):
        b0, b1 = self._read_exact(2)
        fin, opcode = bool(b0 & 0x80), b0 & 0x0F
        if b0 & 0x70:
            raise RelayError("protocol error: reserved bits set")
        if b1 & 0x80:
            raise RelayError("protocol error: the relay sent a masked frame")
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", self._read_exact(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self._read_exact(8))[0]
            if n >> 63:
                raise RelayError("protocol error: frame length has its top bit set")
        if opcode >= 0x8 and (n > 125 or not fin):
            raise RelayError("protocol error: bad control frame")
        if n > self.max_frame:  # refused before reading a single payload byte
            raise RelayError("frame of %d bytes is over the limit of %d bytes" % (n, self.max_frame))
        return fin, opcode, self._read_exact(n)

    def _send_frame(self, opcode, payload):
        self._send_raw(encode_frame(opcode, payload))

    def send_text(self, text, deadline=None):
        self._arm(deadline)
        self._send_frame(OP_TEXT, text.encode("utf-8"))

    def recv_text(self, deadline=None):
        """The next text message (continuation frames joined); pings are answered, binary frames ignored."""
        self._arm(deadline)
        parts, kind, total = None, None, 0
        while True:
            fin, opcode, payload = self._read_frame()
            if opcode == OP_PING:
                self._send_frame(OP_PONG, payload)
                continue
            if opcode == OP_PONG:
                continue
            if opcode == OP_CLOSE:
                if not self._close_sent:  # answer the close handshake, then drop the connection
                    self._close_sent = True
                    try:
                        self._send_frame(OP_CLOSE, payload[:2])
                    except RelayError:
                        pass
                self._shutdown()
                raise RelayError("the relay closed the connection")
            if opcode in (OP_TEXT, OP_BINARY):
                if parts is not None:
                    raise RelayError("protocol error: a new message inside a fragmented one")
                parts, kind, total = [], opcode, 0
            elif opcode == OP_CONT:
                if parts is None:
                    raise RelayError("protocol error: continuation frame without a message")
            else:
                raise RelayError("protocol error: unknown opcode %d" % opcode)
            parts.append(payload)
            total += len(payload)
            if total > self.max_frame:
                raise RelayError("message of over %d bytes refused" % self.max_frame)
            if fin:
                data, done = b"".join(parts), kind
                parts = None
                if done == OP_BINARY:
                    continue
                try:
                    return data.decode("utf-8")
                except UnicodeDecodeError:
                    raise RelayError("protocol error: a text message that is not UTF-8")

    def close(self):
        """Close handshake (send close, wait briefly for the answer), then drop the socket."""
        if self.sock is None:
            return
        try:
            if not self._close_sent:
                self._close_sent = True
                self._arm(time.monotonic() + min(self.timeout, 1.0))
                self._send_frame(OP_CLOSE, struct.pack(">H", 1000))
                for _ in range(16):  # a few leftover data frames may still arrive before the close
                    if self._read_frame()[1] == OP_CLOSE:
                        break
        except RelayError:
            pass
        finally:
            self._shutdown()


# ---------------------------------------------------------------- NIP-01

def match_filter(flt, event):
    """True when `event` (already checked) satisfies the NIP-01 filter `flt`. Unknown keys are ignored."""
    if not isinstance(flt, dict):
        return False
    for key, value in flt.items():
        if key == "ids":
            ok = any(event["id"].startswith(p) for p in value)
        elif key == "authors":
            ok = any(event["pubkey"].startswith(p) for p in value)
        elif key == "kinds":
            ok = event["kind"] in value
        elif key == "since":
            ok = event["created_at"] >= value
        elif key == "until":
            ok = event["created_at"] <= value
        elif len(key) == 2 and key[0] == "#":
            ok = any(len(t) > 1 and t[0] == key[1] and t[1] in value for t in event["tags"])
        else:
            continue
        if not ok:
            return False
    return True


class Relay:
    """One relay: connect, then publish() and query() as often as needed, then close()."""

    def __init__(self, url, timeout=DEFAULT_TIMEOUT, max_frame=MAX_FRAME, proxy=None):
        self.url = url
        self.timeout = timeout
        self.ws = WebSocket(url, timeout=timeout, max_frame=max_frame, proxy=proxy)
        self.dropped = 0  # events the relay sent that failed check_event or matched no filter, in total
        self.ended = None  # how the last query ended: eose, closed, notice, limit, timeout or dropped
        self.notice = None  # the text of the last NOTICE/CLOSED, or the error that ended a query

    def connect(self):
        self.ws.connect()
        return self

    def close(self):
        self.ws.close()

    def __enter__(self):
        return self.connect()

    def __exit__(self, *exc):
        self.close()

    def _next(self, deadline):
        """The next well-formed message as a list; malformed ones are skipped."""
        while True:
            try:
                message = json.loads(self.ws.recv_text(deadline))
            except ValueError:
                continue
            if isinstance(message, list) and message and isinstance(message[0], str):
                return message

    @staticmethod
    def _text(message, index):
        return message[index] if len(message) > index and isinstance(message[index], str) else ""

    def publish(self, event):
        """Send ["EVENT", event] and wait for its ["OK", id, accepted, message]: (accepted, message).
        RelayError (RelayTimeout when nothing answers) if the relay cannot be asked or does not answer."""
        event_id = event.get("id") if isinstance(event, dict) else None
        deadline = time.monotonic() + self.timeout
        self.ws.send_text(json.dumps(["EVENT", event], ensure_ascii=False, separators=(",", ":")), deadline)
        while True:
            try:
                message = self._next(deadline)
            except RelayTimeout:
                self.ws._shutdown()  # maybe mid-frame: the connection cannot be reused (see query)
                raise
            if message[0] == "OK" and len(message) >= 3 and message[1] == event_id and isinstance(message[2], bool):
                return message[2], self._text(message, 3)
            if message[0] == "NOTICE":
                self.notice = self._text(message, 1)

    def query(self, filters, max_events=MAX_EVENTS):
        """Send ["REQ", sub_id, *filters], collect the events until EOSE (or CLOSED, NOTICE, the time limit, a
        lost connection), then send ["CLOSE", sub_id]. Returns only events that pass nostr.check_event and match
        a filter, without duplicates; why the query ended is in `self.ended`."""
        sub = os.urandom(8).hex()
        filters = list(filters)
        deadline = time.monotonic() + self.timeout
        self.ws.send_text(json.dumps(["REQ", sub] + filters, ensure_ascii=False, separators=(",", ":")), deadline)
        events, seen = [], set()
        self.ended, self.notice = None, None
        try:
            while self.ended is None:
                message = self._next(deadline)
                kind = message[0]
                if kind == "EVENT" and len(message) >= 3 and message[1] == sub:
                    event = message[2]
                    if nostr.check_event(event) or not any(match_filter(f, event) for f in filters):
                        self.dropped += 1
                        continue
                    if event["id"] not in seen:
                        seen.add(event["id"])
                        events.append(event)
                        if len(events) >= max_events:
                            self.ended = "limit"
                elif kind == "EOSE" and len(message) >= 2 and message[1] == sub:
                    self.ended = "eose"
                elif kind == "CLOSED" and len(message) >= 2 and message[1] == sub:
                    self.ended, self.notice = "closed", self._text(message, 2)
                elif kind == "NOTICE":
                    self.ended, self.notice = "notice", self._text(message, 1)
        except RelayTimeout:
            # the time ran out maybe in the middle of a frame: the stream is out of step, so the connection
            # cannot be reused (a later send or query on it fails cleanly with "the connection is closed")
            self.ended = "timeout"
            self.ws._shutdown()
        except RelayError as e:
            self.ended, self.notice = "dropped", str(e)
        if self.ended in ("eose", "limit", "notice"):
            try:
                self.ws.send_text(json.dumps(["CLOSE", sub]))
            except RelayError:
                pass
        return events
