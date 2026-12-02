#!/usr/bin/python3
"""revive-market: describe an app release as signed Nostr events that anyone can verify, and move them over relays.

    revive-market [--proxy URL | --tor] COMMAND ...      (publish, fetch, search, review, reviews, install)
    revive-market key new [--force]
    revive-market key show
    revive-market release APK --url URL [--channel main] [--summary TEXT] [--name NAME]
                          [--license SPDX] [--repository URL] [-o FILE]
    revive-market verify FILE.json [--apk APK]
    revive-market publish FILE.json [--relay URL ...]
    revive-market fetch APP_ID [--relay URL ...] [--author NPUB_OR_HEX] [-o FILE.json] [--json]
    revive-market search [TEXT] [--relay URL ...] [--platform PLATFORM|any] [--limit N] [--all] [--json]
    revive-market trust add|remove NPUB_OR_HEX
    revive-market trust list [--json]
    revive-market review APP_ID --author NPUB --rating 1-5 [--text TEXT] [--relay URL ...]
    revive-market reviews APP_ID --author NPUB [--relay URL ...] [--depth 1|2] [--json]
    revive-market install APP_ID [--author NPUB] [--relay URL ...] [--grant GROUP[,GROUP]] [--sdk-int N]
                          [--keep APK_PATH]
    revive-market updates [--relay URL ...] [--json]
    revive-market upgrade APP_ID|--all [--relay URL ...] [--sdk-int N]

The events use the NIP-82 (Software Applications) kinds and tag names Zapstore publishes: an asset (3063),
a release (30063) and an app (32267). release, verify, key and trust work offline; publish, fetch, review and
reviews talk to Nostr relays (relay.py): --relay URL (repeatable), else $XDG_CONFIG_HOME/revive-market/relays,
else three built-in defaults, and only the relays in that list are contacted. The secret key lives in
$XDG_CONFIG_HOME/revive-market/key (default ~/.config/revive-market/key), mode 0600, and is never printed.
A review is a NIP-22 comment (1111) on the app event with a rating tag (revive's convention, not a NIP); reviews
scores them with your web of trust (wot.py): the keys in $XDG_CONFIG_HOME/revive-market/trust and your own key
first, the keys they follow second, everyone else listed but never counted. There is no global rating.
install is fetch, the trust score line of reviews, a download of the asset's url (the one host besides the relays
that is contacted) checked against the asset's sha256 and size, and `revive-android install` for a verified APK;
a successful install is recorded in $XDG_DATA_HOME/revive-market/installed.json (default
~/.local/share/revive-market/installed.json). updates asks the relays for each recorded app's newest release by the
recorded author and lists the ones with a higher version_code (a relay failure is reported, never "no update");
upgrade installs it with the same grants, and refuses another author or another APK signing certificate.
search lists the app events (32267) the asked relays hold, the newest per (author, d), your trusted authors first;
it only sees what those relays hold (Nostr has no global index). With TEXT it also sends each relay a separate
NIP-50 query (a relay without NIP-50 answers CLOSED, which costs nothing), and it leaves out apps whose author
published no release (--all keeps them). --json (search, fetch, reviews, trust list, key
show) makes stdout exactly one JSON document and sends every message to stderr.
--proxy socks5h://host:port (or --tor, the same as --proxy socks5h://127.0.0.1:9050; else the one URL in
$XDG_CONFIG_HOME/revive-market/proxy) makes every relay connection and the APK download of install go through that
SOCKS5 proxy, which resolves the host names; the path used (direct or via the proxy) is said once on stderr, a proxy
that cannot be reached is an error (never a direct connection), and socks5:// or http:// URLs are refused.
Python 3 standard library only. See docs/MARKET.md.
"""
import argparse
import hashlib
import http.client
import importlib.util
import json
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import unicodedata
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SYSTEM_PORT = "/usr/lib/revive/revive_port.py"  # installed next to revive-android by build.sh
REPO_PORT = HERE.parent / "revive-port" / "revive-port.py"  # a checkout
SYSTEM_NOSTR = "/usr/lib/revive/nostr.py"
SYSTEM_RELAY = "/usr/lib/revive/relay.py"
SYSTEM_WOT = "/usr/lib/revive/wot.py"
DEFAULT_RELAYS = ("wss://relay.zapstore.dev", "wss://relay.damus.io", "wss://nos.lol")

KIND_ASSET, KIND_RELEASE, KIND_APP = 3063, 30063, 32267
KIND_NAMES = {KIND_ASSET: "asset", KIND_RELEASE: "release", KIND_APP: "app"}  # a release file holds one of each
KIND_COMMENT = 1111  # a review (NIP-22 comment); not in KIND_NAMES: verify wants exactly one of each of those
PLATFORM = "android-arm64-v8a"  # ATL runs arm64 and Java-only APKs on revive
APK_MIME = "application/vnd.android.package-archive"


class MarketError(Exception):
    """A user-facing error: printed without a traceback, exit status 1."""


def _load_module(name, paths):
    for path in paths:
        if os.path.isfile(path):
            spec = importlib.util.spec_from_file_location(name, str(path))
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            return module
    raise MarketError("%s not found (looked at %s)" % (name, ", ".join(str(p) for p in paths)))


nostr = _load_module("nostr", (HERE / "nostr.py", SYSTEM_NOSTR))


def load_port():
    """revive-port's parser, loaded with importlib: the installed copy, else the one in the checkout."""
    return _load_module("revive_port", (SYSTEM_PORT, REPO_PORT))


_relay_module = None


def load_relay():
    """relay.py (the WebSocket and NIP-01 client), loaded on first use so key/release/verify do not need it."""
    global _relay_module
    if _relay_module is None:
        _relay_module = _load_module("relay", (HERE / "relay.py", SYSTEM_RELAY))
    return _relay_module


_wot_module = None


def load_wot():
    """wot.py (reviews and the web-of-trust score), loaded on first use."""
    global _wot_module
    if _wot_module is None:
        _wot_module = _load_module("wot", (HERE / "wot.py", SYSTEM_WOT))
    return _wot_module


# ---------------------------------------------------------------- keys

def key_path():
    base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
    return Path(base) / "revive-market" / "key"


def new_secret():
    while True:
        secret = os.urandom(32)
        if 1 <= nostr.int_from_bytes(secret) <= nostr.N - 1:
            return secret


def write_key(path, secret, force):
    """Write the hex secret key with mode 0600 from the first byte (POSIX). Refuses to replace a key
    unless `force`."""
    # 0700 for the directory on POSIX; on Windows Python turns a mode into an ACL, the profile is already private
    path.parent.mkdir(mode=0o700 if os.name == "posix" else 0o777, parents=True, exist_ok=True)
    data = (secret.hex() + "\n").encode("ascii")
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL
    target = path
    if path.exists():
        if not force:
            raise MarketError("%s exists; --force replaces the key (the old one is lost for good)" % path)
        target = path.with_name(path.name + ".new")
        if target.exists():
            target.unlink()
    try:
        fd = os.open(str(target), flags, 0o600)
    except FileExistsError:
        raise MarketError("%s exists; --force replaces the key" % path)
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    if os.name == "posix":
        os.chmod(str(target), 0o600)
    if target != path:
        os.replace(str(target), str(path))


def load_secret():
    path = key_path()
    try:
        text = path.read_text(encoding="ascii").strip()
    except OSError:
        raise MarketError("no key at %s (revive-market key new)" % path)
    if os.name == "posix" and path.stat().st_mode & 0o077:
        sys.stderr.write("revive-market: warning: %s is readable by others; chmod 600 it\n" % path)
    try:
        secret = nostr.nsec_decode(text) if text.startswith("nsec1") else bytes.fromhex(text)
        nostr.pubkey_from_secret(secret)
    except ValueError:
        raise MarketError("%s does not hold a valid secret key" % path)
    return secret


def cmd_key_new(args):
    path = key_path()
    secret = new_secret()
    write_key(path, secret, args.force)
    print("key written to %s (mode 0600, never printed)" % path)
    print(nostr.npub_encode(nostr.pubkey_from_secret(secret)))
    return 0


def emit_json(value):
    """The one JSON document of a --json command, on stdout. ASCII only (\\u escapes), so that a console or pipe
    with a legacy encoding cannot break it; every JSON parser reads the same text back."""
    sys.stdout.write(json.dumps(value, ensure_ascii=True, indent=2) + "\n")


def cmd_key_show(args):
    pub = nostr.pubkey_from_secret(load_secret())
    if args.json:
        emit_json({"npub": nostr.npub_encode(pub), "hex": pub.hex()})
        return 0
    print("npub: %s" % nostr.npub_encode(pub))
    print("hex:  %s" % pub.hex())
    return 0


# ---------------------------------------------------------------- APK

def read_apk_info(apk):
    """{package, version, version_code, min_sdk or None, label or None} from the APK's binary manifest."""
    port = load_port()
    try:
        with zipfile.ZipFile(apk) as z:
            root = port.parse_axml(z.read("AndroidManifest.xml"))
        package = root["attrs"].get("package")
        version = root["attrs"].get("versionName")
        version_code = root["attrs"].get("versionCode")
        sdk = next((c["attrs"] for c in root["children"] if c["tag"] == "uses-sdk"), {})
        application = next((c["attrs"] for c in root["children"] if c["tag"] == "application"), {})
        min_sdk = port.to_int(sdk.get("minSdkVersion"), None)
    except Exception as e:  # an untrusted file: a truncated manifest can fail anywhere in the parser
        raise MarketError("cannot read the manifest of %s: %s" % (apk, e))
    if not isinstance(package, str) or not package:
        raise MarketError("the manifest of %s has no package name" % apk)
    if not isinstance(version, str) or not version or version.startswith("@"):
        raise MarketError("the manifest of %s has no readable versionName" % apk)
    if not isinstance(version_code, int) or isinstance(version_code, bool):
        raise MarketError("the manifest of %s has no readable versionCode" % apk)
    label = application.get("label")
    if not isinstance(label, str) or label.startswith("@") or not label.strip():
        label = None  # a resource reference: the strings live in resources.arsc, which is not read
    return {"package": package, "version": version, "version_code": version_code,
            "min_sdk": min_sdk, "label": label}


def file_digest(path):
    """(sha256 hex, size in bytes) of a file, read in chunks."""
    h, size = hashlib.sha256(), 0
    try:
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
                size += len(chunk)
    except OSError as e:
        raise MarketError("cannot read %s: %s" % (path, e))
    return h.hexdigest(), size


# ---------------------------------------------------------------- release

def build_events(secret, info, sha256, size, filename, url, channel="main", summary=None, name=None,
                 license_id=None, repository=None, created_at=None, certificates=()):
    """[asset, release, app] signed events. The tag names are the ones Zapstore's relay parses. `certificates` are
    the sha256 hex of the APK's signing certificates: one apk_certificate_hash tag each."""
    created_at = int(time.time()) if created_at is None else created_at
    package, version = info["package"], info["version"]
    asset_tags = [["i", package], ["x", sha256], ["version", version], ["f", PLATFORM], ["url", url],
                  ["m", APK_MIME], ["size", str(size)], ["version_code", str(info["version_code"])],
                  ["filename", filename]]
    if info.get("min_sdk") is not None:
        asset_tags.append(["min_platform_version", str(info["min_sdk"])])
    asset_tags += [["apk_certificate_hash", certificate] for certificate in certificates]
    asset = nostr.sign_event(secret, KIND_ASSET, asset_tags, "", created_at)  # Zapstore rejects asset content
    release = nostr.sign_event(secret, KIND_RELEASE,
                               [["d", "%s@%s" % (package, version)], ["i", package], ["version", version],
                                ["c", channel], ["e", asset["id"]]], "", created_at)
    app_tags = [["d", package], ["name", name or info.get("label") or package], ["f", PLATFORM]]
    for tag, value in (("summary", summary), ("license", license_id), ("repository", repository)):
        if value:
            app_tags.append([tag, value])
    app = nostr.sign_event(secret, KIND_APP, app_tags, "", created_at)
    return [asset, release, app]


def cmd_release(args):
    if not os.path.isfile(args.apk):
        raise MarketError("%s is not a file" % args.apk)
    secret = load_secret()
    info = read_apk_info(args.apk)
    sha256, size = file_digest(args.apk)
    certificates = apk_certificates(args.apk)
    if not certificates:
        sys.stderr.write("revive-market: no signing certificate could be read from %s: the asset gets no "
                         "apk_certificate_hash tag\n" % args.apk)
    events = build_events(secret, info, sha256, size, os.path.basename(args.apk), args.url,
                          channel=args.channel, summary=args.summary, name=args.name,
                          license_id=args.license, repository=args.repository, certificates=certificates)
    text = json.dumps(events, ensure_ascii=False, indent=2) + "\n"
    if args.output:
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        sys.stderr.write("wrote %d events to %s\n" % (len(events), args.output))
    else:
        sys.stdout.write(text)
    sys.stderr.write("%s@%s signed by %s\n" % (info["package"], info["version"],
                                                nostr.npub_encode(bytes.fromhex(events[0]["pubkey"]))))
    return 0


# ---------------------------------------------------------------- verify

def tag_values(event, name):
    tags = event.get("tags") if isinstance(event, dict) else None
    if not isinstance(tags, list):
        return []
    return [t[1] for t in tags if isinstance(t, list) and len(t) >= 2 and t[0] == name and isinstance(t[1], str)]


def is_sha256_hex(value):
    return len(value) == 64 and all(c in "0123456789abcdef" for c in value)


def apk_certificates(apk):
    """The sha256 hex of every signing certificate of the APK (revive-port's reader); [] when it has none."""
    return load_port().apk_signing_certificates(apk)


def check_certificate(asset, apk, problems, notes):
    """Compare the asset's apk_certificate_hash tags with the APK's signing certificates: every tag must be among
    them (a problem otherwise). An asset without the tag is only reported in `notes` (a list, or None)."""
    wanted = tag_values(asset, "apk_certificate_hash")
    if not wanted:
        if notes is not None:
            notes.append("the asset has no apk_certificate_hash tag: the APK's signing certificate was not checked")
        return
    have = apk_certificates(apk)
    missing = [w for w in wanted if w not in have]
    if missing:
        problems.append("APK signing certificate %s does not match asset apk_certificate_hash %s" % (
            ", ".join(have) if have else "(none readable)", ", ".join(missing)))
    elif notes is not None:
        notes.append("the APK's signing certificate matches the asset's apk_certificate_hash (%s)" % ", ".join(wanted))


def verify_events(events, apk=None, notes=None):
    """Every problem found, as messages; an empty list means the release holds together."""
    if not isinstance(events, list):
        return ["the file must hold a JSON array of events"]
    problems = []
    objects = [e for e in events if isinstance(e, dict)]
    for i, event in enumerate(events):
        kind = event.get("kind") if isinstance(event, dict) else None
        name = KIND_NAMES.get(kind) if isinstance(kind, int) else None  # a list or dict kind is unhashable
        label = "event %d (%s)" % (i, name or "kind %s" % kind)
        problems += ["%s: %s" % (label, p) for p in nostr.check_event(event)]
    found = {}
    for kind, name in KIND_NAMES.items():
        matching = [e for e in objects if e.get("kind") == kind]
        if len(matching) != 1:
            problems.append("expected exactly one %s event (kind %d), found %d" % (name, kind, len(matching)))
        found[name] = matching[0] if len(matching) == 1 else None
    pubkeys = sorted({str(e.get("pubkey")) for e in objects})
    if len(pubkeys) > 1:
        problems.append("the events are signed by different keys: %s" % ", ".join(pubkeys))
    if not all(found.values()):
        return problems
    asset, release, app = found["asset"], found["release"], found["app"]

    def need(event, label, name):
        values = tag_values(event, name)
        if not values:
            problems.append("%s: missing tag '%s'" % (label, name))
        return values

    a_i, a_x, a_version, a_f = (need(asset, "asset", n) for n in ("i", "x", "version", "f"))
    r_d, r_i, r_version, _r_c, r_e = (need(release, "release", n) for n in ("d", "i", "version", "c", "e"))
    p_d, _p_name, _p_f = (need(app, "app", n) for n in ("d", "name", "f"))
    if tag_values(asset, "d"):
        problems.append("asset: must not have a 'd' tag")
    if asset.get("content"):
        problems.append("asset: content must be empty")
    if a_x and not (len(a_x[0]) == 64 and all(c in "0123456789abcdef" for c in a_x[0])):
        problems.append("asset: tag 'x' is not a lowercase sha256 hex")
    if r_i and p_d and r_i[0] != p_d[0]:
        problems.append("release i (%s) != app d (%s)" % (r_i[0], p_d[0]))
    if r_i and a_i and r_i[0] != a_i[0]:
        problems.append("release i (%s) != asset i (%s)" % (r_i[0], a_i[0]))
    if r_d and r_i and r_version and r_d[0] != "%s@%s" % (r_i[0], r_version[0]):
        problems.append("release d (%s) != '<i>@<version>' (%s@%s)" % (r_d[0], r_i[0], r_version[0]))
    if r_e and asset.get("id") not in r_e:
        problems.append("release has no e tag naming the asset id %s" % asset.get("id"))
    elif not r_e:
        pass  # already reported as a missing tag
    if a_version and r_version and a_version[0] != r_version[0]:
        problems.append("asset version (%s) != release version (%s)" % (a_version[0], r_version[0]))
    for value in tag_values(asset, "apk_certificate_hash"):
        if not is_sha256_hex(value):
            problems.append("asset: tag 'apk_certificate_hash' (%s) is not a lowercase sha256 hex" % value)
    if apk is not None:
        try:
            sha256, size = file_digest(apk)
        except MarketError as e:
            problems.append(str(e))
        else:
            if a_x and a_x[0] != sha256:
                problems.append("APK sha256 %s does not match asset x %s" % (sha256, a_x[0]))
            sizes = tag_values(asset, "size")
            if not sizes:
                problems.append("asset: missing tag 'size' (cannot compare with the APK)")
            elif sizes[0] != str(size):
                problems.append("APK size %d does not match asset size %s" % (size, sizes[0]))
            check_certificate(asset, apk, problems, notes)
    return problems


def load_events(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError) as e:
        raise MarketError("cannot read %s: %s" % (path, e))


def cmd_verify(args):
    events = load_events(args.file)
    notes = []
    problems = verify_events(events, args.apk, notes)
    if problems:
        for p in problems:
            sys.stderr.write("FAIL: %s\n" % p)
        return 1
    release = next(e for e in events if e["kind"] == KIND_RELEASE)
    print("OK: %d events signed by %s, release %s" % (
        len(events), nostr.npub_encode(bytes.fromhex(release["pubkey"])), tag_values(release, "d")[0]))
    for note in notes:
        print("note: %s" % note)
    return 0


# ---------------------------------------------------------------- relays

def relays_path():
    base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
    return Path(base) / "revive-market" / "relays"


def read_relay_file(path):
    """The URLs in a relays file: one per line, '#' starts a comment, blank lines are skipped."""
    try:
        text = Path(path).read_text(encoding="utf-8")
    except (OSError, ValueError) as e:
        raise MarketError("cannot read %s: %s" % (path, e))
    return [line.split("#", 1)[0].strip() for line in text.splitlines() if line.split("#", 1)[0].strip()]


def relay_list(flags):
    """The relays to contact, and only those: --relay flags, else the relays file, else the defaults."""
    if flags:
        urls, source = list(flags), "--relay"
    elif relays_path().is_file():
        urls, source = read_relay_file(relays_path()), str(relays_path())
        if not urls:
            raise MarketError("%s lists no relay (add one URL per line, or delete the file for the defaults)" % source)
    else:
        urls, source = list(DEFAULT_RELAYS), "built-in defaults"
    module, checked = load_relay(), []
    for url in urls:
        url = url.strip()
        try:
            secure, host, _port, _path = module.parse_url(url)
        except module.RelayError as e:
            raise MarketError("%s: %s" % (source, e))
        if not secure and host not in ("localhost", "127.0.0.1", "::1"):
            sys.stderr.write("revive-market: warning: %s is not encrypted (ws://); wss:// is safer\n" % url)
        if url not in checked:
            checked.append(url)
    return checked


TOR_PROXY = "socks5h://127.0.0.1:9050"  # what --tor means: the Tor daemon's default SOCKS port on this machine
NETWORK_COMMANDS = ("publish", "fetch", "search", "review", "reviews", "install", "updates", "upgrade")  # the commands that connect
_route = {"proxy": None, "announced": False}


def proxy_path():
    base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
    return Path(base) / "revive-market" / "proxy"


def check_proxy(url):
    """`url` when it is a socks5h://host:port proxy, else a MarketError saying what is wrong."""
    module = load_relay()
    try:
        module.parse_proxy(url)
    except module.RelayError as e:
        raise MarketError(str(e))
    return url


def resolve_proxy(args):
    """The proxy URL for this run, or None for direct connections: --proxy or --tor, else the first (only) URL of
    $XDG_CONFIG_HOME/revive-market/proxy ('#' starts a comment, blank lines are ignored), else None. A URL that is
    not socks5h://host:port is refused, wherever it comes from."""
    flag, tor = getattr(args, "proxy", None), getattr(args, "tor", False)
    if flag is not None and tor:
        raise MarketError("use --proxy URL or --tor, not both")
    if flag is not None:
        return check_proxy(flag.strip())
    if tor:
        return TOR_PROXY
    path = proxy_path()
    if not path.is_file():
        return None
    try:
        text = path.read_text(encoding="utf-8")
    except (OSError, ValueError) as e:
        raise MarketError("cannot read %s: %s" % (path, e))
    urls = [line.split("#", 1)[0].strip() for line in text.splitlines() if line.split("#", 1)[0].strip()]
    if len(urls) != 1:
        raise MarketError("%s must hold exactly one proxy URL, socks5h://host:port (found %d); delete the file to "
                          "connect directly" % (path, len(urls)))
    try:
        return check_proxy(urls[0])
    except MarketError as e:
        raise MarketError("%s: %s" % (path, e))


def use_proxy(url):
    """Set the proxy (None: direct) for the connections of this run; the route is announced again on first use."""
    _route["proxy"], _route["announced"] = url, False


def route():
    """The proxy URL connections go through (None: direct). With a proxy the first call says so on stderr, once;
    a direct connection (the default) stays silent, as it always was."""
    proxy = _route["proxy"]
    if not _route["announced"]:
        _route["announced"] = True
        if proxy:
            sys.stderr.write("revive-market: connecting via %s (the proxy resolves host names)\n" % proxy)
    return proxy


def proxy_failure(error):
    return "%s (nothing was contacted directly: with a proxy there is no fallback)" % error


def connect_relays(urls, timeout):
    """Open every relay in `urls`; the unreachable ones are reported and left out. A proxy that cannot be used
    stops everything with an error."""
    module, sessions = load_relay(), []
    proxy = route()
    extra = {"proxy": proxy} if proxy else {}
    for url in urls:
        session = module.Relay(url, timeout=timeout, **extra)
        try:
            session.connect()
        except module.ProxyError as e:
            for opened in sessions:
                opened.close()
            raise MarketError(proxy_failure(e))
        except module.RelayError as e:
            sys.stderr.write("revive-market: %s: unreachable: %s\n" % (url, e))
            continue
        sessions.append(session)
    return sessions


def gather(sessions, filters, quiet=False, answered=None, limited=None):
    """The valid events matching `filters` on all open relays, without duplicates (relay.py has already run
    nostr.check_event on every one). `quiet`: report no relay problem on stderr. `answered`: a list that gets the
    url of every relay whose answer ended normally (EOSE, or the event limit). `limited`: a list that gets the url
    of every relay whose answer ended with the event limit (so it may be cut short)."""
    module, found = load_relay(), {}
    for session in sessions:
        before = session.dropped
        try:
            events = session.query(filters)
        except module.RelayError as e:
            if not quiet:
                sys.stderr.write("revive-market: %s: %s\n" % (session.url, e))
            continue
        if answered is not None and session.ended in ("eose", "limit"):
            answered.append(session.url)
        if limited is not None and session.ended == "limit":
            limited.append(session.url)
        if session.ended != "eose" and not quiet:
            sys.stderr.write("revive-market: %s: answer incomplete (%s%s)\n" % (
                session.url, session.ended, ": " + session.notice if session.notice else ""))
        if session.dropped > before and not quiet:
            sys.stderr.write("revive-market: %s: dropped %d invalid event(s)\n" % (
                session.url, session.dropped - before))
        for event in events:
            found.setdefault(event["id"], event)
    return list(found.values())


# ---------------------------------------------------------------- publish

def event_label(event):
    """What an event is called in the per-relay report."""
    return KIND_NAMES.get(event["kind"]) or ("review" if event["kind"] == KIND_COMMENT else "kind %d" % event["kind"])


def send_events(events, urls, timeout):
    """Send every event to every relay in `urls`, print one line per relay and event, and return how many relays
    accepted all of them."""
    module, proxy = load_relay(), route()
    extra = {"proxy": proxy} if proxy else {}
    complete = 0
    for url in urls:
        session, statuses = module.Relay(url, timeout=timeout, **extra), []
        try:
            session.connect()
            for event in events:
                accepted, message = session.publish(event)
                statuses.append("accepted" if accepted else "rejected: %s" % (message or "no reason given"))
        except module.ProxyError as e:  # the same for every relay: stop, nothing goes out another way
            raise MarketError(proxy_failure(e))
        except module.RelayError as e:
            statuses += ["unreachable: %s" % e] * (len(events) - len(statuses))
        finally:
            session.close()
        for event, status in zip(events, statuses):
            print("%s  %-7s %s  %s" % (url, event_label(event), event["id"][:12], status))
        if all(s == "accepted" for s in statuses):
            complete += 1
    return complete


def cmd_publish(args):
    events = load_events(args.file)
    problems = verify_events(events)
    if problems:
        for p in problems:
            sys.stderr.write("FAIL: %s\n" % p)
        sys.stderr.write("revive-market: refusing to publish %s: it does not pass verify\n" % args.file)
        return 1
    return 0 if send_events(events, relay_list(args.relay), args.timeout) else 1


# ---------------------------------------------------------------- fetch

def parse_author(text):
    """An npub1... or 64 hex characters -> lowercase hex pubkey."""
    text = text.strip()
    if text.startswith("npub1"):
        try:
            return nostr.npub_decode(text).hex()
        except ValueError:
            raise MarketError("%s is not a valid npub" % text)
    if len(text) == 64 and all(c in "0123456789abcdefABCDEF" for c in text):
        return text.lower()
    raise MarketError("--author must be an npub1... or 64 hex characters")


def newest(events):
    """The newest event (NIP-01: on a tie the lowest id wins)."""
    return min(events, key=lambda e: (-e["created_at"], e["id"]))


def fetch_release(args, action="write"):
    """([asset, release, app], the author's hex key) for args.app_id, found on the relay list and run through
    verify. One author rule for fetch and install: several authors and no --author lists them and stops. `action`
    is what the caller would do with the events, for the refusal message."""
    app_id = args.app_id
    author = parse_author(args.author) if args.author else None
    sessions = connect_relays(relay_list(args.relay), args.timeout)
    if not sessions:
        raise MarketError("no relay could be reached")
    try:
        want_app = {"kinds": [KIND_APP], "#d": [app_id], "limit": 50}
        want_release = {"kinds": [KIND_RELEASE], "#i": [app_id], "limit": 200}
        if author:
            want_app["authors"] = want_release["authors"] = [author]
        apps, releases = {}, {}
        for event in gather(sessions, [want_app, want_release]):
            if author and event["pubkey"] != author:
                continue
            if event["kind"] == KIND_APP and tag_values(event, "d")[:1] == [app_id]:
                apps.setdefault(event["pubkey"], []).append(event)
            elif event["kind"] == KIND_RELEASE and tag_values(event, "i")[:1] == [app_id]:
                releases.setdefault(event["pubkey"], []).append(event)
        authors = sorted(set(apps) | set(releases))
        rows = []
        for pub in authors:
            name = tag_values(newest(apps[pub]), "name")[:1] if pub in apps else []
            version = tag_values(newest(releases[pub]), "version")[:1] if pub in releases else []
            rows.append("  %s  %s  %s" % (nostr.npub_encode(bytes.fromhex(pub)), name[0] if name else "(no app event)",
                                          version[0] if version else "(no release)"))
        if not authors:
            raise MarketError("no relay has %s%s (asked %d relay(s))" % (
                app_id, " by that author" if author else "", len(sessions)))
        if author is None and len(authors) > 1:
            listing = sys.stderr if getattr(args, "json", False) else sys.stdout  # --json: stdout stays JSON
            print("%d authors published %s (npub, app name, newest version):" % (len(authors), app_id), file=listing)
            print("\n".join(rows), file=listing)
            raise MarketError("pick the author you trust with --author NPUB: trust is your choice, revive-market "
                              "does not pick one for you")
        if author is None:
            sys.stderr.write("revive-market: one author published %s:\n%s\n" % (app_id, rows[0]))
        pub = authors[0]
        if pub not in apps or pub not in releases:
            raise MarketError("%s published no %s for %s" % (
                nostr.npub_encode(bytes.fromhex(pub)), "release" if pub in apps else "app event", app_id))
        app, release = newest(apps[pub]), newest(releases[pub])
        asset_ids = [v for v in tag_values(release, "e") if len(v) == 64 and all(c in "0123456789abcdef" for c in v)]
        if not asset_ids:
            raise MarketError("the release %s names no asset (no e tag)" % tag_values(release, "d")[:1])
        wanted = {"kinds": [KIND_ASSET], "ids": asset_ids[:20], "authors": [pub], "limit": len(asset_ids[:20])}
        assets = [e for e in gather(sessions, [wanted])
                  if e["kind"] == KIND_ASSET and e["id"] in asset_ids and e["pubkey"] == pub]
        if len(assets) > 1:  # a release for several platforms: keep the one revive runs
            assets = [e for e in assets if PLATFORM in tag_values(e, "f")]
        if len(assets) != 1:
            raise MarketError("expected one asset for the release, found %d on these relays" % len(assets))
    finally:
        for session in sessions:
            session.close()
    out = [assets[0], release, app]  # the order `release` writes: asset, release, app
    problems = verify_events(out)
    if problems:
        for p in problems:
            sys.stderr.write("FAIL: %s\n" % p)
        raise MarketError("refusing to %s what the relays sent: it does not pass verify" % action)
    return out, pub


def cmd_fetch(args):
    out, pub = fetch_release(args, "write")
    release = out[1]
    text = json.dumps(out, ensure_ascii=False, indent=2) + "\n"
    if args.output:
        with open(args.output, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        sys.stderr.write("wrote %d events to %s\n" % (len(out), args.output))
    if args.json:  # the same events as the file (and as without --json), on stdout even with -o
        emit_json(out)
    elif not args.output:
        sys.stdout.write(text)
    sys.stderr.write("%s signed by %s (not verified against any APK yet: use verify --apk)\n" % (
        tag_values(release, "d")[0], nostr.npub_encode(bytes.fromhex(pub))))
    return 0


# ---------------------------------------------------------------- search

SEARCH_LIMIT = 100  # app events asked of each relay unless --limit says otherwise


def find_apps(events, text, platform, roots):
    """The apps among app `events` (kind 32267): the newest event for each (author, d), kept when `text`
    (case-insensitive, may be empty) is in the app id, name or summary, trusted authors (`roots`, hex keys)
    first, then by name. `platform`: only events with that f tag, None for all."""
    best = {}
    for event in events:
        if not isinstance(event, dict) or event.get("kind") != KIND_APP:
            continue
        app_id = (tag_values(event, "d") or [""])[0]
        if not app_id or (platform and platform not in tag_values(event, "f")):
            continue
        key = (str(event["pubkey"]).lower(), app_id)
        best[key] = newest([best[key], event]) if key in best else event
    needle, apps = text.casefold(), []
    for (pub, app_id), event in best.items():
        name = (tag_values(event, "name") or [app_id])[0]
        summary = (tag_values(event, "summary") or [""])[0]
        if needle and not any(needle in field.casefold() for field in (app_id, name, summary)):
            continue
        apps.append({"app_id": app_id, "name": name, "summary": summary,
                     "npub": nostr.npub_encode(bytes.fromhex(pub)), "pubkey": pub, "trusted": pub in roots,
                     "platforms": tag_values(event, "f"), "license": (tag_values(event, "license") or [None])[0],
                     "repository": (tag_values(event, "repository") or [None])[0],
                     "created_at": event["created_at"]})
    apps.sort(key=lambda a: (not a["trusted"], a["name"].casefold(), a["name"], a["app_id"], a["pubkey"]))
    return apps


def app_line(app, width):
    """One app as a line of at most `width` characters: name, app id, short npub, first line of the summary."""
    line = "%s  %s  %s...  %s" % (one_line(app["name"], 60), one_line(app["app_id"], 60), app["npub"][:16],
                                 one_line(app["summary"]))
    line = line.rstrip()
    if len(line) > width:
        line = line[:width - 3] + "..." if width > 3 else line[:max(width, 1)]
    return line


RELEASE_CHUNK = 10  # apps (authors and app ids) per release query filter: small, so a relay's cap is rarely hit
RELEASE_BATCH = 5  # release filters per REQ: measured on relay.zapstore.dev, 1, 3 and 5 end with EOSE, 10 time out
RELEASE_TRUNCATED = 200  # ponytail: heuristic for the unknown caps of relays (often a few hundred events per REQ)


def mark_releases(sessions, apps):
    """Set app["has_release"] on every app: True when a release event (30063) of the app's author carries an i tag
    equal to its app id; otherwise False only when EVERY relay asked answered the REQ that carried the app's chunk
    (ended "eose"), none ended it with "limit", and fewer than RELEASE_TRUNCATED release events matched the chunk;
    otherwise None (unknown, never hidden): a relay that failed, timed out, was closed or cut its answer short may
    be the one that holds the release (the others often hold almost none), so only all of them together can say no.
    The apps are split into chunks of RELEASE_CHUNK, one filter each; the filters are sent several to a REQ
    (RELEASE_BATCH per REQ, so 233 apps are 24 filters in 5 REQs per relay, not 24 round trips). Every chunk is
    judged on its own: the release events that match its filter (author and app id among the chunk's), and
    how the relays ended the REQ that carried it."""
    chunks = []
    for start in range(0, len(apps), RELEASE_CHUNK):
        chunk = apps[start:start + RELEASE_CHUNK]
        flt = {"kinds": [KIND_RELEASE], "authors": sorted({a["pubkey"] for a in chunk}),
               "#i": sorted({a["app_id"] for a in chunk})}
        chunks.append((chunk, flt))
    for start in range(0, len(chunks), RELEASE_BATCH):
        batch = chunks[start:start + RELEASE_BATCH]
        answered, limited = [], []
        events = gather(sessions, [flt for _, flt in batch], answered=answered, limited=limited)
        every_relay_answered = len(answered) == len(sessions) and not limited  # all ended "eose"
        releases = [e for e in events if e.get("kind") == KIND_RELEASE]
        for chunk, flt in batch:
            authors, app_ids = set(flt["authors"]), set(flt["#i"])
            mine = [e for e in releases if str(e["pubkey"]).lower() in authors
                    and any(i in app_ids for i in tag_values(e, "i"))]
            have = {(str(e["pubkey"]).lower(), i) for e in mine for i in tag_values(e, "i")}
            unseen = False if every_relay_answered and len(mine) < RELEASE_TRUNCATED else None
            for app in chunk:
                app["has_release"] = True if (app["pubkey"], app["app_id"]) in have else unseen


def cmd_search(args):
    platform = None if args.platform == "any" else args.platform
    flt = {"kinds": [KIND_APP], "limit": args.limit}
    if platform:
        flt["#f"] = [platform]
    roots = set(trust_roots())
    sessions = connect_relays(relay_list(args.relay), args.timeout)
    if not sessions:
        raise MarketError("no relay could be reached")
    try:
        events = gather(sessions, [flt])
        if args.text:
            # a separate REQ: a relay without NIP-50 answers it with CLOSED, which must not cost the plain query's
            # events; find_apps filters again, so a relay that ignores `search` changes nothing
            known = {event["id"] for event in events}
            events += [e for e in gather(sessions, [dict(flt, search=args.text)], quiet=True) if e["id"] not in known]
        apps = find_apps(events, args.text, platform, roots)
        mark_releases(sessions, apps)
    finally:
        for session in sessions:
            session.close()
    found, hidden = len(apps), 0
    if not args.all:
        shown = [app for app in apps if app["has_release"] is not False]
        hidden, apps = len(apps) - len(shown), shown
    if args.json:
        emit_json({"relays": len(sessions), "apps": apps})
    else:
        width = shutil.get_terminal_size((80, 24)).columns
        for app in apps:
            print(app_line(app, width))
    if hidden:
        sys.stderr.write("revive-market: %d app(s) without a release hidden (--all lists them)\n" % hidden)
    if not found:  # when apps were found and all hidden, the line above says it
        sys.stderr.write("revive-market: no app found on the %d relay(s) asked (search only sees what they "
                         "hold)\n" % len(sessions))
    return 0


# ---------------------------------------------------------------- trust list

def trust_path():
    base = os.environ.get("XDG_CONFIG_HOME") or os.path.join(os.path.expanduser("~"), ".config")
    return Path(base) / "revive-market" / "trust"


def trust_key_of(line):
    """The hex key on a trust-list line ('#' starts a comment), or None for a blank, comment or unreadable line."""
    item = line.split("#", 1)[0].strip()
    if not item:
        return None
    try:
        return parse_author(item)
    except MarketError:
        return None


def read_trust_lines():
    try:
        return trust_path().read_text(encoding="utf-8").splitlines()
    except FileNotFoundError:
        return []
    except (OSError, ValueError) as e:
        raise MarketError("cannot read %s: %s" % (trust_path(), e))


def read_trust():
    """The trusted hex keys in file order, without duplicates. A line that is not a key is reported and skipped."""
    keys = []
    for number, line in enumerate(read_trust_lines(), 1):
        key = trust_key_of(line)
        if key is None:
            if line.split("#", 1)[0].strip():
                sys.stderr.write("revive-market: %s line %d is not an npub or hex key: skipped\n" % (trust_path(), number))
        elif key not in keys:
            keys.append(key)
    return keys


def write_trust_lines(lines):
    path = trust_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name(path.name + ".new")
    try:
        with open(str(temp), "w", encoding="utf-8", newline="\n") as f:
            f.write("".join(line + "\n" for line in lines))
        os.replace(str(temp), str(path))
    except OSError as e:
        raise MarketError("cannot write %s: %s" % (path, e))


def trust_arg(text):
    try:
        return parse_author(text)
    except MarketError:
        raise MarketError("%s is not an npub1... or 64 hex characters" % text)


def own_pubkey():
    """The hex public key of the user's own key, or None when there is no key file yet."""
    if not key_path().is_file():
        return None
    return nostr.pubkey_from_secret(load_secret()).hex()


def trust_roots():
    """The roots of the web of trust: the trust list plus the user's own key."""
    roots, own = read_trust(), own_pubkey()
    if own and own not in roots:
        roots.append(own)
    return roots


def cmd_trust_add(args):
    key = trust_arg(args.key)
    label = nostr.npub_encode(bytes.fromhex(key))
    if key in read_trust():
        print("already trusted: %s" % label)
        return 0
    write_trust_lines(read_trust_lines() + [key])
    print("trusted: %s" % label)
    return 0


def cmd_trust_remove(args):
    key = trust_arg(args.key)
    lines = read_trust_lines()
    kept = [line for line in lines if trust_key_of(line) != key]
    if len(kept) == len(lines):
        raise MarketError("%s is not in the trust list" % nostr.npub_encode(bytes.fromhex(key)))
    write_trust_lines(kept)
    print("removed: %s" % nostr.npub_encode(bytes.fromhex(key)))
    return 0


def cmd_trust_list(args):
    keys, own = read_trust(), own_pubkey()
    if args.json:  # stdout: the one document
        def entry(key):
            return {"npub": nostr.npub_encode(bytes.fromhex(key)), "hex": key}
        emit_json({"keys": [entry(k) for k in keys], "own": entry(own) if own else None})
        if not keys and not own:
            sys.stderr.write("no roots yet: add keys with `revive-market trust add NPUB_OR_HEX`\n")
        return 0
    for key in keys:
        print("%s  %s" % (nostr.npub_encode(bytes.fromhex(key)), key))
    if own:
        print("%s  %s  (your own key: always a root)" % (nostr.npub_encode(bytes.fromhex(own)), own))
    if not keys and not own:
        print("no roots yet: add keys with `revive-market trust add NPUB_OR_HEX`")
    return 0


# ---------------------------------------------------------------- reviews

def rating_value(text):
    if text not in ("1", "2", "3", "4", "5"):
        raise argparse.ArgumentTypeError("%r is not a rating from 1 to 5" % text)
    return int(text)


def one_line(text, limit=120):
    """The first line of untrusted text, safe to print: control and format characters become '?'."""
    lines = text.strip().splitlines()
    line = "".join("?" if unicodedata.category(c)[0] == "C" else c for c in (lines[0] if lines else ""))
    if len(line) > limit:
        line = line[:limit - 3] + "..."
    encoding = getattr(sys.stdout, "encoding", None) or "utf-8"
    return line.encode(encoding, "replace").decode(encoding, "replace")


def cmd_review(args):
    wot = load_wot()
    author = parse_author(args.author)
    secret = load_secret()
    tags = wot.review_tags(author, args.app_id, args.rating)
    event = nostr.sign_event(secret, wot.KIND_COMMENT, tags, args.text)
    sys.stderr.write("review of %s by %s (rating %d) signed by %s\n" % (
        args.app_id, nostr.npub_encode(bytes.fromhex(author)), args.rating,
        nostr.npub_encode(bytes.fromhex(event["pubkey"]))))
    return 0 if send_events([event], relay_list(args.relay), args.timeout) else 1


def describe(group):
    text = "%d review%s" % (group["count"], "" if group["count"] == 1 else "s")
    return text + (", mean %.2f" % group["mean"] if group["mean"] is not None else "")


def collect_reviews(author, app_id, relay_flags, timeout, depth):
    """(web-of-trust result, number of relays asked, roots) for one app of one author (hex key)."""
    wot = load_wot()
    where = wot.coordinate(author, app_id)
    roots = trust_roots()
    sessions = connect_relays(relay_list(relay_flags), timeout)
    if not sessions:
        raise MarketError("no relay could be reached")
    try:
        follows_of = {}
        if depth == 2 and roots:
            lists = []
            for i in range(0, len(roots), 100):
                batch = roots[i:i + 100]
                lists += gather(sessions, [{"kinds": [wot.KIND_FOLLOWS], "authors": batch, "limit": 3 * len(batch)}])
            follows_of = wot.parse_follow_list(lists)
        found = {e["id"]: e for e in gather(sessions, [{"kinds": [wot.KIND_COMMENT], "#A": [where], "limit": 500}])}
        # the newest reviews may all be strangers' (cheap to fake): ask for the reviews that count by name too
        wanted = list(roots)
        for root in roots:
            wanted += sorted(k for k in follows_of.get(root, ()) if k not in wanted)
        if len(wanted) > 1000:
            sys.stderr.write("revive-market: %d keys count here, asking for the reviews of the first 1000\n" % len(wanted))
            wanted = wanted[:1000]
        for i in range(0, len(wanted), 100):
            batch = wanted[i:i + 100]
            for e in gather(sessions, [{"kinds": [wot.KIND_COMMENT], "#A": [where], "authors": batch, "limit": 200}]):
                found[e["id"]] = e
    finally:
        for session in sessions:
            session.close()
    result = wot.score(wot.parse_reviews(found.values(), author, app_id), roots, follows_of, author)
    return result, len(sessions), roots


def score_line(result, roots, depth):
    """The one line `reviews` prints about the score (also printed by `install`)."""
    if not roots:
        return ("you have no roots yet (no trusted keys, no key of your own): score unavailable. "
                "Add keys with `revive-market trust add NPUB_OR_HEX`.")
    if result["score"] is None:
        return "score: none yet (no review by your trusted keys%s)" % (" or the keys they follow" if depth == 2 else "")
    counted = result["trusted"]["count"] + result["second"]["count"]
    return "score: %.2f / 5 (weighted mean of %d review%s: %d trusted, weight 1; %d second-degree, weight 0.5)" % (
        result["score"], counted, "" if counted == 1 else "s", result["trusted"]["count"], result["second"]["count"])


def group_json(group):
    """One group of the score as the --json shape: count, mean (null without reviews), the reviews."""
    return {"count": group["count"], "mean": group["mean"],
            "reviews": [{"npub": nostr.npub_encode(bytes.fromhex(r["reviewer"])), "rating": r["rating"],
                         "text": r["text"], "created_at": r["created_at"]} for r in group["reviews"]]}


def cmd_reviews(args):
    author, app_id = parse_author(args.author), args.app_id
    result, asked, roots = collect_reviews(author, app_id, args.relay, args.timeout, args.depth)
    header = "reviews of %s by %s (%d relay(s) asked, depth %d)" % (
        app_id, nostr.npub_encode(bytes.fromhex(author)), asked, args.depth)
    if args.json:  # stdout: the one document; the human summary goes to stderr
        sys.stderr.write(header + "\n" + score_line(result, roots, args.depth) + "\n")
        document = {"score": result["score"]}
        for name in ("trusted", "second", "others", "author"):
            document[name] = group_json(result[name])
        emit_json(document)
        return 0
    print(header)
    print(score_line(result, roots, args.depth))
    for name, label in (("trusted", "trusted (weight 1)"), ("second", "second-degree (weight 0.5)")):
        print("%s: %s" % (label, describe(result[name])))
        for review in result[name]["reviews"]:
            print("  %s  %d  %s" % (nostr.npub_encode(bytes.fromhex(review["reviewer"])), review["rating"],
                                    one_line(review["text"])))
    print("others (not counted): %s" % describe(result["others"]))
    if result["author"]["count"]:
        print("the app author's own review (not counted): %s" % describe(result["author"]))
    return 0


# ---------------------------------------------------------------- install

MAX_DOWNLOAD = 512 << 20  # the most install reads when the asset has no (usable) size tag, and the most ever


def revive_android_command():
    """The command that runs `revive-android`: the one on PATH, else the copy next to this checkout."""
    found = shutil.which("revive-android")
    if found:
        return [found]
    checkout = HERE.parent / "atl" / "revive-android"
    if checkout.is_file():
        return [sys.executable, str(checkout)]  # a checkout may have lost the executable bit
    raise MarketError("revive-android not found (looked on PATH and at %s)" % checkout)


class _Redirects(urllib.request.HTTPRedirectHandler):
    """Follows redirects to http(s) only, and never from https down to http."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        target = urllib.parse.urlsplit(newurl).scheme.lower()
        if target not in ("http", "https"):
            raise MarketError("the download redirects to %s, which is not http or https" % newurl)
        if urllib.parse.urlsplit(req.full_url).scheme.lower() == "https" and target == "http":
            raise MarketError("the download redirects from https to http (%s): refused" % newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


class _SocksConnection:
    """What the http and https connections below share: the socket comes from the SOCKS5 proxy `proxy` (set by
    _socks_connection) with the host name from the URL sent to it as a domain name, so that no lookup happens
    here. Whatever goes wrong is an OSError, which urllib reports as a failed download: never a direct connection."""
    proxy = None

    def _tunnel(self):
        module = load_relay()
        timeout = self.timeout if isinstance(self.timeout, (int, float)) else module.DEFAULT_TIMEOUT
        try:
            return module.socks5_connect(self.proxy, self.host, self.port, timeout)
        except module.RelayError as e:
            raise OSError(str(e))


class _SocksHTTPConnection(_SocksConnection, http.client.HTTPConnection):
    def connect(self):
        self.sock = self._tunnel()


class _SocksHTTPSConnection(_SocksConnection, http.client.HTTPSConnection):
    def connect(self):
        sock = self._tunnel()
        try:  # the default context: the certificate chain and the host name of the URL are verified
            self.sock = ssl.create_default_context().wrap_socket(sock, server_hostname=self.host)
        except BaseException:
            sock.close()
            raise


def _socks_connection(base, proxy):
    return type(base.__name__, (base,), {"proxy": proxy})


class _SocksHTTPHandler(urllib.request.HTTPHandler):
    def __init__(self, proxy):
        super().__init__()
        self._connection = _socks_connection(_SocksHTTPConnection, proxy)

    def http_open(self, req):
        return self.do_open(self._connection, req)


class _SocksHTTPSHandler(urllib.request.HTTPSHandler):
    def __init__(self, proxy):
        super().__init__()
        self._connection = _socks_connection(_SocksHTTPSConnection, proxy)

    def https_open(self, req):
        return self.do_open(self._connection, req)


def download(url, directory, limit, timeout):
    """Stream `url` into a new temporary file in `directory`, reading at most `limit` bytes; returns its path.
    The file is removed again when anything goes wrong. With a proxy (--proxy, --tor) every connection, redirects
    included, goes through it; if it cannot be used the download fails."""
    proxy = route()
    # no environment proxies: only the asset's own host is contacted; https verifies certificates (default context)
    handlers = [urllib.request.ProxyHandler({}), _Redirects]
    if proxy:
        handlers += [_SocksHTTPHandler(proxy), _SocksHTTPSHandler(proxy)]
    opener = urllib.request.build_opener(*handlers)
    fd, temp = tempfile.mkstemp(prefix=".revive-market-", suffix=".apk", dir=directory)
    try:
        with os.fdopen(fd, "wb") as f:
            try:
                request = urllib.request.Request(url, headers={"User-Agent": "revive-market"})
                with opener.open(request, timeout=timeout) as response:
                    length = response.headers.get("Content-Length")
                    if length and length.isascii() and length.isdigit() and int(length) > limit:
                        raise MarketError("the server announces %s bytes, more than the %d the release allows"
                                          % (length, limit))
                    got = 0
                    while True:
                        chunk = response.read(min(1 << 16, limit + 1 - got))
                        if not chunk:
                            break
                        got += len(chunk)
                        if got > limit:
                            raise MarketError("the download is larger than the %d bytes the release allows: stopped"
                                              % limit)
                        f.write(chunk)
            except (OSError, ValueError, http.client.HTTPException) as e:  # URLError, HTTPError, timeouts
                raise MarketError("cannot download %s: %s" % (url, e))
    except BaseException:
        remove_quietly(temp)
        raise
    return temp


def remove_quietly(path):
    try:
        os.unlink(path)
    except OSError:
        pass


def cmd_install(args):
    android = revive_android_command()  # fail before downloading anything
    out, pub = fetch_release(args, "install")
    return install_release(args, android, out, pub)


def install_release(args, android, out, pub, pinned=None):
    """Download the asset of `out` ([asset, release, app] from fetch_release), verify it and run `revive-android
    install`; on success record the app in installed.json. `pinned` is the installed.json record of an upgrade: the
    author and the APK's signing certificate must be the recorded ones, else nothing is installed. Returns the exit
    status of revive-android."""
    asset = out[0]
    author = nostr.npub_encode(bytes.fromhex(pub))
    if pinned is not None and pub != pinned["author"]:
        raise MarketError("refusing to upgrade %s: the release is by %s, the installed version by %s; an update "
                          "must come from the same author" % (
                              args.app_id, author, nostr.npub_encode(bytes.fromhex(pinned["author"]))))
    try:  # information, not a gate: no reviews, no roots or no relay all still install
        result, _asked, roots = collect_reviews(pub, args.app_id, args.relay, args.timeout, 2)
        trust = score_line(result, roots, 2)
    except MarketError as e:
        trust = "score unavailable (%s)" % e
    print("trust: %s by %s: %s" % (args.app_id, author, trust))
    urls = tag_values(asset, "url")
    if not urls:
        raise MarketError("the asset has no url tag: nothing to download")
    url = urls[0]
    parts = urllib.parse.urlsplit(url)
    if parts.scheme.lower() not in ("http", "https") or not parts.hostname:
        raise MarketError("the asset url %s is not an http or https address" % url)
    sizes = tag_values(asset, "size")
    limit = MAX_DOWNLOAD
    if sizes and sizes[0].isascii() and sizes[0].isdigit():
        limit = min(int(sizes[0]), MAX_DOWNLOAD)
    keep = os.path.abspath(args.keep) if args.keep else None
    directory = os.path.dirname(keep) if keep else tempfile.gettempdir()
    if not os.path.isdir(directory):
        raise MarketError("%s is not a folder" % directory)
    print("downloading %s (at most %d bytes)" % (url, limit))
    temp = download(url, directory, limit, args.timeout)  # next to the final location; removed on any failure
    try:
        notes = []
        problems = verify_events(out, temp, notes)  # sha256, size and the signing certificate
        if problems:
            for p in problems:
                sys.stderr.write("FAIL: %s\n" % p)
            raise MarketError("the download does not match the release: nothing was installed")
        sha256, size = file_digest(temp)
        print("verified: sha256 %s, %d bytes match the release" % (sha256, size))
        for note in notes:
            print("note: %s" % note)
        certificates = found_certificates(temp)
        if pinned is not None:
            check_same_app(pinned, temp, certificates)
        apk = temp
        if keep:
            try:
                os.replace(temp, keep)
            except OSError as e:
                raise MarketError("cannot keep the APK at %s: %s" % (keep, e))
            apk = keep
        command = android + ["install", apk]
        for group in args.grant:
            command += ["--grant", group]
        if args.sdk_int is not None:
            command += ["--sdk-int", str(args.sdk_int)]
        sys.stdout.flush()
        sys.stderr.flush()
        try:
            status = subprocess.call(command)
        except OSError as e:
            raise MarketError("cannot run revive-android: %s" % e)
        if status == 0:
            record_install(args, asset, pub, apk, sha256, certificates)
        return status
    finally:
        remove_quietly(temp)  # gone after a failure or an install; already moved when --keep named a path


# ---------------------------------------------------------------- installed apps, updates, upgrades

def installed_path():
    base = os.environ.get("XDG_DATA_HOME") or os.path.join(os.path.expanduser("~"), ".local", "share")
    return Path(base) / "revive-market" / "installed.json"


def load_installed():
    """{package: record} from installed.json; {} when nothing was installed yet. A file that cannot be read is an
    error and never an empty list: writing a new one over it would lose what was installed."""
    path = installed_path()
    try:
        with open(str(path), encoding="utf-8") as f:
            data = json.load(f)
    except FileNotFoundError:
        return {}
    except (OSError, ValueError) as e:
        raise MarketError("cannot read %s: %s (repair it or move it away)" % (path, e))
    if not isinstance(data, dict) or not all(isinstance(v, dict) for v in data.values()):
        raise MarketError("%s is not a JSON object of installed apps (repair it or move it away)" % path)
    return data


def save_installed(data):
    """Write installed.json atomically: a temporary file in the same folder, flushed to disk, then renamed over it,
    so a reader (or a crash) sees the old file or the new one, never half of one."""
    path = installed_path()
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, temp = tempfile.mkstemp(prefix=".installed-", suffix=".tmp", dir=str(path.parent))
    except OSError as e:
        raise MarketError("cannot write %s: %s" % (path, e))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            json.dump(data, f, ensure_ascii=True, indent=2, sort_keys=True)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(temp, str(path))
    except OSError as e:
        remove_quietly(temp)
        raise MarketError("cannot write %s: %s" % (path, e))
    except BaseException:
        remove_quietly(temp)
        raise


def found_certificates(apk):
    """The signing certificates actually found in the APK: [] when none can be read (an untrusted file)."""
    try:
        return sorted(set(apk_certificates(apk)))
    except MarketError:
        raise
    except Exception:
        return []


def asset_version_code(asset):
    """The asset's version_code tag as an int, or None when it has none or it is not a number."""
    values = tag_values(asset, "version_code")[:1]
    if values and values[0].isascii() and values[0].isdigit():
        return int(values[0])
    return None


def record_install(args, asset, pub, apk, sha256, certificates):
    """Remember a successful install in installed.json, keyed by the Android package. Never fails the install: a
    problem is reported on stderr (the app then gets no updates)."""
    try:
        info = read_apk_info(apk)  # what the APK itself says; the asset's tags when the manifest cannot be read
    except MarketError:
        info = None
    package = info["package"] if info else (tag_values(asset, "i") or [None])[0]
    version = info["version"] if info else (tag_values(asset, "version") or [None])[0]
    version_code = info["version_code"] if info else asset_version_code(asset)
    if not package or version is None or version_code is None:
        sys.stderr.write("revive-market: warning: installed, but the release names no package, version or "
                         "version_code, so it is not recorded and will get no updates\n")
        return
    record = {"app_id": args.app_id, "author": pub, "version": version, "version_code": version_code,
              "sha256": sha256, "certificates": certificates, "sdk_int": args.sdk_int,
              "installed_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    try:
        installed = load_installed()
        before = installed.get(package)
        if before and (before.get("author") != pub or before.get("certificates") != certificates):
            sys.stderr.write("revive-market: note: %s was installed from another author or with another signing "
                             "certificate before; the record now follows this one\n" % package)
        installed[package] = record
        save_installed(installed)
    except MarketError as e:
        sys.stderr.write("revive-market: warning: installed, but not recorded (%s); it will get no updates\n" % e)
        return
    print("recorded %s %s (version_code %d) in %s" % (package, version, version_code, installed_path()))


def check_same_app(record, apk, certificates):
    """Refuse (MarketError) an upgrade APK that is not the recorded app: another signing certificate, another
    package, or not a newer version. The author was checked before. A different certificate is exactly what a
    stolen relay or a new key would bring, so it is never accepted here: to replace the app on purpose, remove it
    (revive-android remove) and install the new one."""
    recorded = sorted(set(record.get("certificates") or []))
    if not certificates or certificates != recorded:
        raise MarketError(
            "refusing to upgrade %s: the APK is signed with certificate %s but the installed version with %s; an "
            "update must keep the signing certificate. If you mean to replace the app, remove it (revive-android "
            "remove) and install the new one" % (record["app_id"], ", ".join(certificates) or "(none readable)",
                                                  ", ".join(recorded) or "(none recorded)"))
    try:
        info = read_apk_info(apk)
    except MarketError:
        return  # no readable manifest: the signed release tags were all there is to go on
    if info["package"] != record["package"]:
        raise MarketError("refusing to upgrade %s: the APK is the package %s, the installed app is %s" % (
            record["app_id"], info["package"], record["package"]))
    if info["version_code"] <= record["version_code"]:
        raise MarketError("refusing to upgrade %s: the APK has version_code %d, not newer than the installed %d" % (
            record["app_id"], info["version_code"], record["version_code"]))


def record_problem(record):
    """Why an installed.json record cannot be used (a string), or None."""
    if not isinstance(record.get("app_id"), str) or not record["app_id"]:
        return "the record has no app_id"
    author = record.get("author")
    if not isinstance(author, str) or not is_sha256_hex(author):
        return "the record has no author key"
    code = record.get("version_code")
    if not isinstance(code, int) or isinstance(code, bool):
        return "the record has no version_code"
    certificates = record.get("certificates", [])
    if not isinstance(certificates, list) or not all(isinstance(c, str) for c in certificates):
        return "the record's certificates are not a list"
    return None


def newest_release(args, package, record):
    """(events, author hex, version_code) of the newest release the recorded author published for the recorded
    app id. MarketError when the relays cannot say."""
    problem = record_problem(record)
    if problem:
        raise MarketError(problem)
    ask = argparse.Namespace(app_id=record["app_id"], author=record["author"], relay=args.relay,
                             timeout=args.timeout, json=True)
    events, pub = fetch_release(ask, "update")
    if pub != record["author"]:
        raise MarketError("the release is by %s, not by the recorded author; an update must come from the same "
                          "author" % nostr.npub_encode(bytes.fromhex(pub)))
    code = asset_version_code(events[0])
    if code is None:
        raise MarketError("the newest release has no version_code")
    return events, pub, code


def cmd_updates(args):
    installed = load_installed()
    found, failed, checked = [], [], 0
    for package in sorted(installed):
        record = installed[package]
        try:
            events, pub, code = newest_release(args, package, record)
        except MarketError as e:  # reported, and never to be mistaken for "no update"
            sys.stderr.write("revive-market: %s: cannot check for an update: %s\n" % (package, e))
            failed.append({"package": package, "app_id": record.get("app_id"), "error": str(e)})
            continue
        checked += 1
        if code > record["version_code"]:
            found.append({"package": package, "app_id": record["app_id"],
                          "author": record["author"], "installed_version": record.get("version"),
                          "installed_version_code": record["version_code"],
                          "available_version": (tag_values(events[0], "version") or [None])[0],
                          "available_version_code": code})
    if args.json:
        emit_json({"updates": found, "checked": checked, "failed": failed})
    else:
        for u in found:
            print("%s  %s (%d) -> %s (%d)  by %s" % (
                u["package"], u["installed_version"], u["installed_version_code"], u["available_version"],
                u["available_version_code"], nostr.npub_encode(bytes.fromhex(u["author"]))))
        print("%d update(s) available, %d app(s) checked%s" % (
            len(found), checked, ", %d could not be checked" % len(failed) if failed else ""))
    return 1 if failed else 0


def parse_granted(text):
    """The groups of the "Granted:" line of `revive-android permissions PACKAGE`. This is revive-android's text
    format (out_groups in tools/atl/revive_android.py): "Granted: network, files", or "Granted: none"; if that
    format changes, this is the one function to change."""
    for line in text.splitlines():
        if line.startswith("Granted:"):
            names = [n.strip() for n in line[len("Granted:"):].split(",")]
            return [n for n in names if n and n != "none"]
    raise MarketError("revive-android permissions printed no 'Granted:' line")


def installed_grants(android, package):
    """The groups currently granted to the installed `package`, read from revive-android."""
    try:
        done = subprocess.run(android + ["permissions", package], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              universal_newlines=True)
    except OSError as e:
        raise MarketError("cannot run revive-android: %s" % e)
    if done.returncode != 0:
        raise MarketError("cannot read the grants of %s: %s" % (package, done.stderr.strip() or done.stdout.strip()))
    return parse_granted(done.stdout)


def upgrade_one(args, android, package, record):
    """Upgrade one recorded app; returns an exit status."""
    events, pub, code = newest_release(args, package, record)
    if code <= record["version_code"]:
        print("%s is up to date (version_code %d)" % (package, record["version_code"]))
        return 0
    grants = installed_grants(android, package)  # kept as they are: the reinstall starts from the groups in the APK
    sdk_int = args.sdk_int if args.sdk_int is not None else record.get("sdk_int")
    print("upgrading %s: %s (%d) -> %s (%d), keeping grants: %s" % (
        package, record.get("version"), record["version_code"], (tag_values(events[0], "version") or ["?"])[0], code,
        ", ".join(grants) or "none"))
    ask = argparse.Namespace(app_id=record["app_id"], author=record["author"], relay=args.relay,
                             timeout=args.timeout, grant=grants, sdk_int=sdk_int, keep=None, json=False)
    return install_release(ask, android, events, pub, pinned=dict(record, package=package))


def cmd_upgrade(args):
    if bool(args.app_id) == bool(args.all):
        raise MarketError("name one APP_ID or give --all")
    installed = load_installed()
    if args.all:
        targets = sorted(installed)
    else:
        targets = sorted(p for p, r in installed.items() if args.app_id in (p, r.get("app_id")))
        if not targets:
            raise MarketError("%s is not in %s: install it with revive-market install first" % (
                args.app_id, installed_path()))
        if len(targets) > 1:
            raise MarketError("%s matches several installed packages (%s)" % (args.app_id, ", ".join(targets)))
    if not targets:
        print("nothing is recorded in %s" % installed_path())
        return 0
    android = revive_android_command()  # fail before contacting anything
    status = 0
    for package in targets:
        try:
            result = upgrade_one(args, android, package, installed[package])
        except MarketError as e:
            if not args.all:
                raise
            sys.stderr.write("revive-market: %s: %s\n" % (package, e))
            result = 1
        status = status or result
    return status


# ---------------------------------------------------------------- command line

def positive_float(text):
    try:
        value = float(text)
    except ValueError:
        value = 0.0
    if not 0 < value <= 3600:  # also refuses inf and nan; a huge value overflows socket.settimeout
        raise argparse.ArgumentTypeError("%r is not a number of seconds between 0 and 3600" % text)
    return value


def positive_int(text):
    try:
        value = int(text)
    except ValueError:
        value = 0
    if value < 1:
        raise argparse.ArgumentTypeError("%r is not a positive number" % text)
    return value


def add_proxy_options(parser, default):
    """--proxy URL and --tor. `default` None/False on the main parser, argparse.SUPPRESS on a command's own."""
    parser.add_argument("--proxy", metavar="URL", default=None if default is None else default,
                        help="reach relays and the APK download through this SOCKS5 proxy, socks5h://host:port "
                             "(the proxy resolves the host names); also read from $XDG_CONFIG_HOME/revive-market/proxy")
    parser.add_argument("--tor", action="store_true", default=False if default is None else default,
                        help="same as --proxy %s (a local Tor)" % TOR_PROXY)


def build_parser():
    parser = argparse.ArgumentParser(prog="revive-market", description=__doc__.split("\n")[0])
    add_proxy_options(parser, None)
    sub = parser.add_subparsers(dest="command", required=True)
    key = sub.add_parser("key", help="manage the signing key")
    key_sub = key.add_subparsers(dest="key_command", required=True)
    new = key_sub.add_parser("new", help="create a secret key; prints the npub")
    new.add_argument("--force", action="store_true", help="replace an existing key")
    new.set_defaults(func=cmd_key_new)
    show = key_sub.add_parser("show", help="print npub and hex public key (never the secret)")
    show.add_argument("--json", action="store_true", help="print {npub, hex} as JSON (never the secret)")
    show.set_defaults(func=cmd_key_show)
    rel = sub.add_parser("release", help="sign asset, release and app events for an APK")
    rel.add_argument("apk")
    rel.add_argument("--url", required=True, help="where the APK can be downloaded")
    rel.add_argument("--channel", default="main")
    rel.add_argument("--summary")
    rel.add_argument("--name")
    rel.add_argument("--license", help="SPDX identifier")
    rel.add_argument("--repository", help="source repository URL")
    rel.add_argument("-o", "--output", help="write the JSON here instead of stdout")
    rel.set_defaults(func=cmd_release)
    ver = sub.add_parser("verify", help="check a release file; exit 0 only when everything holds")
    ver.add_argument("file")
    ver.add_argument("--apk", help="also check sha256 and size against this APK")
    ver.set_defaults(func=cmd_verify)
    pub = sub.add_parser("publish", help="verify a release file, then send its events to relays")
    pub.add_argument("file")
    pub.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    pub.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    pub.set_defaults(func=cmd_publish)
    fet = sub.add_parser("fetch", help="get an app's release events from relays; the output passes verify")
    fet.add_argument("app_id", metavar="APP_ID")
    fet.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    fet.add_argument("--author", metavar="NPUB_OR_HEX", help="only this author's release")
    fet.add_argument("-o", "--output", help="write the JSON here instead of stdout")
    fet.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    fet.add_argument("--json", action="store_true",
                     help="print the events array on stdout (also with -o), messages on stderr")
    fet.set_defaults(func=cmd_fetch)
    trust = sub.add_parser("trust", help="the keys whose reviews count for you (a local list)")
    trust_sub = trust.add_subparsers(dest="trust_command", required=True)
    for name, helptext, func in (("add", "trust a key", cmd_trust_add), ("remove", "stop trusting a key", cmd_trust_remove)):
        one = trust_sub.add_parser(name, help=helptext)
        one.add_argument("key", metavar="NPUB_OR_HEX")
        one.set_defaults(func=func)
    tl = trust_sub.add_parser("list", help="print the trust list")
    tl.add_argument("--json", action="store_true", help="print one JSON document on stdout, messages on stderr")
    tl.set_defaults(func=cmd_trust_list)
    rev = sub.add_parser("review", help="sign a review (rating 1-5) of an app and publish it to relays")
    rev.add_argument("app_id", metavar="APP_ID")
    rev.add_argument("--author", required=True, metavar="NPUB_OR_HEX", help="the app's author (whose app event is reviewed)")
    rev.add_argument("--rating", required=True, type=rating_value, metavar="1-5")
    rev.add_argument("--text", default="", help="the review text (may be empty)")
    rev.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    rev.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    rev.set_defaults(func=cmd_review)
    rvs = sub.add_parser("reviews", help="the reviews of an app, scored by your web of trust")
    rvs.add_argument("app_id", metavar="APP_ID")
    rvs.add_argument("--author", required=True, metavar="NPUB_OR_HEX", help="the app's author")
    rvs.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    rvs.add_argument("--depth", type=int, choices=(1, 2), default=2,
                     help="1: only your own keys count; 2: also the keys they follow (default)")
    rvs.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    rvs.add_argument("--json", action="store_true", help="print one JSON document on stdout, messages on stderr")
    rvs.set_defaults(func=cmd_reviews)
    ins = sub.add_parser("install", help="fetch an app's release, download and verify the APK, install it in the sandbox")
    ins.add_argument("app_id", metavar="APP_ID")
    ins.add_argument("--author", metavar="NPUB_OR_HEX", help="only this author's release")
    ins.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    ins.add_argument("--grant", action="append", default=[], metavar="GROUP[,GROUP]",
                     help="groups to grant, passed to revive-android install")
    ins.add_argument("--sdk-int", type=positive_int, metavar="N", help="the SDK_INT the app sees, passed to revive-android")
    ins.add_argument("--keep", metavar="APK_PATH", help="keep the verified APK at this path")
    ins.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay or download operation")
    ins.set_defaults(func=cmd_install)
    sea = sub.add_parser("search", help="list the apps the relays hold, your trusted authors first")
    sea.add_argument("text", nargs="?", default="", metavar="TEXT",
                     help="only apps whose app id, name or summary contains this (case-insensitive)")
    sea.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    sea.add_argument("--platform", default=PLATFORM, metavar="PLATFORM",
                     help="the platform tag to ask for (default %s); 'any' asks for no platform" % PLATFORM)
    sea.add_argument("--limit", type=positive_int, default=SEARCH_LIMIT, metavar="N",
                     help="app events asked of each relay (default %d)" % SEARCH_LIMIT)
    sea.add_argument("--all", action="store_true",
                     help="also list apps whose author published no release (hidden by default)")
    sea.add_argument("--json", action="store_true", help="print one JSON document on stdout, messages on stderr")
    sea.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    sea.set_defaults(func=cmd_search)
    upd = sub.add_parser("updates", help="list the installed apps whose author published a newer version")
    upd.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    upd.add_argument("--json", action="store_true", help="print one JSON document on stdout, messages on stderr")
    upd.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay operation")
    upd.set_defaults(func=cmd_updates)
    upg = sub.add_parser("upgrade", help="install the newer version of an installed app (same author, same "
                                         "signing certificate, same grants)")
    upg.add_argument("app_id", nargs="?", metavar="APP_ID")
    upg.add_argument("--all", action="store_true", help="upgrade every installed app that has a newer version")
    upg.add_argument("--relay", action="append", metavar="URL", help="a relay (repeatable); replaces the relay list")
    upg.add_argument("--sdk-int", type=positive_int, metavar="N",
                     help="the SDK_INT the app sees (default: the one recorded at install, if any)")
    upg.add_argument("--timeout", type=positive_float, default=10.0, help="seconds per relay or download operation")
    upg.set_defaults(func=cmd_upgrade)
    for name in NETWORK_COMMANDS:  # also accepted after the command (`install APP --tor`); SUPPRESS keeps a value given before it
        add_proxy_options(sub.choices[name], argparse.SUPPRESS)
    return parser


def main(argv=None):
    args = build_parser().parse_args(argv)
    try:
        # only the commands that talk to a network read the proxy settings: `key` or `verify` must work even
        # when the proxy file is broken
        use_proxy(resolve_proxy(args) if args.command in NETWORK_COMMANDS else None)
        return args.func(args)
    except MarketError as e:
        sys.stderr.write("revive-market: %s\n" % e)
        return 1


if __name__ == "__main__":
    sys.exit(main())
