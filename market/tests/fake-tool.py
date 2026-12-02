#!/usr/bin/env python3
"""A fake `revive-market` and `revive-android` for tst_marketbackend.

The backend runs it as `python fake-tool.py ARGS...`. It prints canned output in the documented shapes
(docs/MARKET.md "JSON output", and revive-android's "Requests:" / "Granted:" text), chosen by the first
argument: search, fetch, reviews, install, permissions. Every call appends its argv, as one JSON array per
line, to the file in $FAKE_TOOL_LOG.

Environment:
  FAKE_TOOL_LOG      file that collects the argv of every call
  FAKE_TOOL_MODE     "fail": print a message on stderr and exit 3 (install prints its log lines first)
                     "badjson": print text that is not JSON (and not a permission list) and exit 0
  FAKE_TOOL_SCORE    "none": `reviews` has no score (nobody you trust has reviewed the app)
  FAKE_TOOL_GRANTED  groups `permissions` reports as granted before grant/revoke (default "network")
  FAKE_TOOL_INSTALLED "0": `permissions` exits 1 (the package is not installed); anything else: it is installed
  FAKE_TOOL_GATE     `install` waits after its "downloading" line until this file exists (a running install)
  FAKE_TOOL_KEY_FILE the user's key exists only while this file does: `key show` and `review` fail with
                     "no key at ..." without it and `key new` creates it (unset: there is a key)
  FAKE_TOOL_TRUST_FILE  the trust list, one key per line, changed by `trust add|remove` (unset: `trust list`
                     reports one fixed key and add/remove change nothing)
  FAKE_TOOL_TRUST_GATE  `trust add|remove` waits until this file exists (a trust edit that is still running)
  FAKE_TOOL_KEY_NEW_FAIL  any value: `key new` (when there is no key) fails with a message on stderr, exit 1
                     (`key new` also waits for FAKE_TOOL_GATE, like `install`)

Commands besides the ones above: `trust list --json`, `trust add|remove KEY`, `key show --json`, `key new`, and
`review APP --author HEX --rating N [--text T]` (progress lines on stderr; FAKE_TOOL_MODE=fail makes it fail).
"""
import json
import os
import sys
import time

AUTHOR = "a" * 64
OTHER = "b" * 64
APP_ID = "org.maps.viewer"
GRANTABLE = ("network", "camera", "microphone", "files")

APPS = [
    {"app_id": APP_ID, "name": "Atlas", "summary": "Offline maps and routes", "npub": "npub1" + "q" * 58,
     "pubkey": AUTHOR, "trusted": True, "platforms": ["android-arm64-v8a"], "license": "MIT",
     "repository": None, "created_at": 1700000000},
    {"app_id": "com.chat.app", "name": "Pigeon", "summary": "Talk to your friends", "npub": "npub1" + "w" * 58,
     "pubkey": OTHER, "trusted": False, "platforms": ["android-arm64-v8a"], "license": None,
     "repository": None, "created_at": 1700000100},
]


def event(kind, tags):
    return {"id": "1" * 64, "pubkey": AUTHOR, "created_at": 1700000000, "kind": kind, "tags": tags,
            "content": "", "sig": "0" * 128}


def fetch_document(app_id=APP_ID):
    asset = event(3063, [["i", app_id], ["x", "ab" * 32], ["version", "1.2.0"], ["f", "android-arm64-v8a"],
                         ["url", "https://example.invalid/atlas-1.2.0.apk"],
                         ["m", "application/vnd.android.package-archive"], ["size", "2048576"],
                         ["version_code", "12"], ["filename", "atlas-1.2.0.apk"]])
    release = event(30063, [["d", app_id + "@1.2.0"], ["i", app_id], ["version", "1.2.0"], ["c", "main"],
                            ["e", asset["id"]]])
    app = event(32267, [["d", app_id], ["name", "Atlas"], ["f", "android-arm64-v8a"],
                        ["summary", "Offline maps and routes"]])
    return [asset, release, app]


def empty_group():
    return {"count": 0, "mean": None, "reviews": []}


def reviews_document():
    if os.environ.get("FAKE_TOOL_SCORE") == "none":
        return {"score": None, "trusted": empty_group(), "second": empty_group(),
                "others": {"count": 5, "mean": 1.0, "reviews": []}, "author": empty_group()}
    return {
        "score": 4.0,
        "trusted": {"count": 2, "mean": 4.5, "reviews": [
            {"npub": "npub1" + "e" * 58, "rating": 4, "text": "solid", "created_at": 1700000300},
            {"npub": "npub1" + "r" * 58, "rating": 5, "text": "great", "created_at": 1700000200}]},
        "second": {"count": 1, "mean": 2.0, "reviews": [
            {"npub": "npub1" + "t" * 58, "rating": 2, "text": "meh", "created_at": 1700000100}]},
        "others": {"count": 5, "mean": 1.0, "reviews": []},
        "author": empty_group(),
    }


def permissions_text(args):
    granted = [g for g in os.environ.get("FAKE_TOOL_GRANTED", "network").split(",") if g]
    lines = []
    if len(args) >= 4 and args[2] in ("grant", "revoke"):
        group = args[3]
        if args[2] == "grant" and group not in granted:
            granted.append(group)
        if args[2] == "revoke":
            granted = [g for g in granted if g != group]
        lines.append("%s %s for %s (takes effect at the next start)"
                     % ("Granted" if args[2] == "grant" else "Revoked", group, args[1]))
    granted = [g for g in GRANTABLE if g in granted]
    lines.append("Requests: network, camera, location")
    lines.append("Granted: %s" % (", ".join(granted) or "none"))
    lines.append("Not available in the sandbox: location")
    return "\n".join(lines) + "\n"


def say(stream, text):
    stream.write(text + "\n")
    stream.flush()


def wait_for_gate(variable="FAKE_TOOL_GATE"):
    """With the variable (FAKE_TOOL_GATE) set, waits (at most 30 s) until that file exists: a running command."""
    gate = os.environ.get(variable)
    deadline = time.time() + 30
    while gate and not os.path.exists(gate) and time.time() < deadline:
        time.sleep(0.02)


OWN = {"npub": "npub1" + "k" * 58, "hex": "9" * 64}
NO_KEY = "revive-market: no key at %s (revive-market key new)"
DEFAULT_TRUST = ["npub1" + "e" * 58]  # what `trust list` reports without FAKE_TOOL_TRUST_FILE


def key_file():
    return os.environ.get("FAKE_TOOL_KEY_FILE")


def have_key():
    """Without FAKE_TOOL_KEY_FILE there is a key; with it, only while that file exists (`key new` writes it)."""
    path = key_file()
    return path is None or os.path.exists(path)


def trust_lines():
    path = os.environ.get("FAKE_TOOL_TRUST_FILE")
    if not path:
        return list(DEFAULT_TRUST)
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        return [line.strip() for line in f if line.strip()]


def trust_entry(text):
    if text.startswith("npub1"):
        return {"npub": text, "hex": "e" * 64}
    return {"npub": "npub1" + text[:20], "hex": text}


def valid_key(text):
    if text.startswith("npub1"):
        return len(text) > 5
    return len(text) == 64 and all(c in "0123456789abcdef" for c in text)


def trust_edit(sub, key):
    wait_for_gate("FAKE_TOOL_TRUST_GATE")  # a trust edit that is still running
    if not valid_key(key):
        say(sys.stderr, "revive-market: %s is not an npub1... or 64 hex characters" % key)
        return 1
    lines = trust_lines()
    if sub == "add":
        if key in lines:
            say(sys.stdout, "already trusted: %s" % key)
            return 0
        lines.append(key)
    else:
        if key not in lines:
            say(sys.stderr, "revive-market: %s is not in the trust list" % key)
            return 1
        lines.remove(key)
    path = os.environ.get("FAKE_TOOL_TRUST_FILE")
    if path:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("".join(line + "\n" for line in lines))
    say(sys.stdout, ("trusted: %s" if sub == "add" else "removed: %s") % key)
    return 0


def main(argv):
    log = os.environ.get("FAKE_TOOL_LOG")
    if log:
        with open(log, "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(argv) + "\n")
    mode = os.environ.get("FAKE_TOOL_MODE", "")
    mode_key_new_fail = bool(os.environ.get("FAKE_TOOL_KEY_NEW_FAIL"))
    command = argv[0] if argv else ""
    args = argv[1:]

    if command == "install":  # progress goes to stderr, like the real command
        say(sys.stderr, "trust: %s by npub1%s: score 4.00 / 5" % (args[0] if args else "?", "q" * 58))
        say(sys.stderr, "downloading https://example.invalid/atlas-1.2.0.apk (at most 2048576 bytes)")
        wait_for_gate()
        if mode == "fail":
            say(sys.stderr, "FAIL: sha256 differs from the release")
            return 3
        say(sys.stderr, "verified: sha256 %s, 2048576 bytes match the release" % ("ab" * 32))
        say(sys.stderr, "Installed %s (Atlas)" % (args[0] if args else "?"))
        return 0
    if command == "review":  # like install: progress on stderr, and a failure prints its lines first
        if not have_key():
            say(sys.stderr, NO_KEY % key_file())
            return 1
        app = args[0] if args else "?"
        rating = args[args.index("--rating") + 1] if "--rating" in args else "?"
        say(sys.stderr, "review of %s by npub1%s (rating %s) signed by %s" % (app, "q" * 58, rating, OWN["npub"]))
        if mode == "fail":
            say(sys.stderr, "FAIL: no relay accepted the event")
            return 1
        say(sys.stderr, "published to 2 of 2 relays")
        return 0
    if mode == "fail":
        say(sys.stderr, "fake-tool: simulated failure")
        return 3
    if mode == "badjson":
        say(sys.stdout, "this is not json {")
        return 0

    if command == "search":
        text = args[args.index("--") + 1].lower() if "--" in args else ""
        found = [a for a in APPS if text in a["name"].lower() or text in a["app_id"].lower()
                 or text in a["summary"].lower()]
        say(sys.stdout, json.dumps({"relays": 2, "apps": found}))
    elif command == "fetch":
        say(sys.stdout, json.dumps(fetch_document(args[0] if args else APP_ID)))
    elif command == "reviews":
        say(sys.stdout, json.dumps(reviews_document()))
    elif command == "permissions":
        if os.environ.get("FAKE_TOOL_INSTALLED") == "0":  # revive-android exits non-zero for an unknown package
            say(sys.stderr, "fake-tool: %s is not installed" % (args[0] if args else "?"))
            return 1
        sys.stdout.write(permissions_text(argv))
        sys.stdout.flush()
    elif command == "trust":
        sub = args[0] if args else ""
        if sub == "list":
            own = OWN if have_key() else None
            say(sys.stdout, json.dumps({"keys": [trust_entry(t) for t in trust_lines()], "own": own}))
        elif sub in ("add", "remove") and len(args) >= 2:
            return trust_edit(sub, args[-1])  # the key is the last word, also after a "--"
        else:
            say(sys.stderr, "fake-tool: usage: trust add|remove KEY | trust list --json")
            return 2
    elif command == "key":
        sub = args[0] if args else ""
        if sub == "show":
            if not have_key():
                say(sys.stderr, NO_KEY % key_file())
                return 1
            say(sys.stdout, json.dumps(OWN))
        elif sub == "new":
            if have_key():
                say(sys.stderr, "revive-market: a key exists already (--force replaces it)")
                return 1
            wait_for_gate()  # with FAKE_TOOL_GATE the key is generated only once the gate file exists
            if mode_key_new_fail:
                say(sys.stderr, "revive-market: cannot write the key file (simulated)")
                return 1
            with open(key_file(), "w", encoding="utf-8", newline="\n") as f:
                f.write("0" * 64 + "\n")
            say(sys.stdout, "created a key: %s" % OWN["npub"])
        else:
            say(sys.stderr, "fake-tool: usage: key new | key show --json")
            return 2
    else:
        say(sys.stderr, "fake-tool: unknown command %r" % command)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
