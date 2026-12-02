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
"""
import json
import os
import sys
import time

AUTHOR = "a" * 64
OTHER = "b" * 64
APP_ID = "org.maps.viewer"
GRANTABLE = ("network", "camera", "audio", "files")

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


def wait_for_gate():
    """With FAKE_TOOL_GATE set, `install` waits (at most 30 s) until that file exists: a running install."""
    gate = os.environ.get("FAKE_TOOL_GATE")
    deadline = time.time() + 30
    while gate and not os.path.exists(gate) and time.time() < deadline:
        time.sleep(0.02)


def main(argv):
    log = os.environ.get("FAKE_TOOL_LOG")
    if log:
        with open(log, "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(argv) + "\n")
    mode = os.environ.get("FAKE_TOOL_MODE", "")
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
    else:
        say(sys.stderr, "fake-tool: unknown command %r" % command)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
