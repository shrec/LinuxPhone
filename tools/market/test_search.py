"""Tests for `revive-market search` and the --json output. Run: python tools/market/test_search.py
Standard library only, no network (Linux and Windows): every relay is the FakeRelay of test_relay.py, a small
WebSocket server on 127.0.0.1, and the key, trust list and relay list live in a temporary XDG_CONFIG_HOME."""
import contextlib
import io
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from test_relay import RelayTestCase, make_events, market, nostr, run  # noqa: E402

PLATFORM = market.PLATFORM
APP_KEYS = {"app_id", "name", "summary", "npub", "pubkey", "trusted", "platforms", "license", "repository",
            "created_at"}


def app_event(secret, app_id, name=None, summary=None, platforms=(PLATFORM,), created_at=1700000000, license_id=None):
    """A signed app event (kind 32267) with the given tags; `platforms` may be empty (no f tag)."""
    tags = [["d", app_id]]
    if name is not None:
        tags.append(["name", name])
    tags += [["f", p] for p in platforms]
    if summary is not None:
        tags.append(["summary", summary])
    if license_id is not None:
        tags.append(["license", license_id])
    return nostr.sign_event(secret, market.KIND_APP, tags, "", created_at)


def npub_of(secret):
    return nostr.npub_encode(nostr.pubkey_from_secret(secret))


class SearchCase(RelayTestCase):
    def setUp(self):
        super().setUp()
        self.alice, self.bob = market.new_secret(), market.new_secret()

    def search(self, fake, *argv):
        return run("search", *argv, "--relay", fake.url, "--timeout", "3")

    def apps(self, fake, *argv):
        """The documented `apps` list of `search --json`, after checking stdout is one JSON document."""
        code, out, err = self.search(fake, "--json", *argv)
        self.assertEqual(code, 0, err)
        document = json.loads(out)
        self.assertEqual(set(document), {"relays", "apps"})
        return document["apps"]

    def ids(self, fake, *argv):
        return [a["app_id"] for a in self.apps(fake, *argv)]

    def last_filter(self, fake):
        return [m for m in fake.messages if m[0] == "REQ"][-1][2]


class SearchTests(SearchCase):
    def test_text_matches_app_id_name_and_summary_ignoring_case(self):
        fake = self.fake()
        fake.events.extend([
            app_event(self.alice, "org.maps.viewer", "Atlas", "A viewer"),            # the app id matches
            app_event(self.alice, "com.chat.app", "Pigeon", "Talk about MAPS"),      # the summary matches
            app_event(self.alice, "org.notes", "Treasure Maps", "Write things"),     # the name matches
            app_event(self.alice, "net.fun.game", "Zeta", "Play"),                   # nothing matches
        ])
        self.assertEqual(self.ids(fake, "maps"), ["org.maps.viewer", "com.chat.app", "org.notes"])  # by name
        self.assertEqual(self.ids(fake, "MAPS"), self.ids(fake, "maps"))
        self.assertEqual(self.ids(fake, "MaPs"), self.ids(fake, "maps"))
        self.assertEqual(self.ids(fake, "NET.FUN"), ["net.fun.game"])
        self.assertEqual(self.ids(fake, "talk about"), ["com.chat.app"])
        self.assertEqual(self.ids(fake), ["org.maps.viewer", "com.chat.app", "org.notes", "net.fun.game"])  # all
        self.assertEqual(self.ids(fake, ""), self.ids(fake))
        code, out, err = self.search(fake, "--json", "no such thing")
        self.assertEqual((code, json.loads(out)["apps"]), (0, []))
        self.assertIn("no app found", err)

    def test_an_app_without_a_name_is_listed_under_its_app_id(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.plain", None))
        apps = self.apps(fake)
        self.assertEqual([(a["app_id"], a["name"], a["summary"]) for a in apps], [("org.plain", "org.plain", "")])

    def test_only_the_newest_event_of_each_author_and_app_counts(self):
        fake = self.fake()
        fake.events.extend([
            app_event(self.alice, "org.atlas", "Atlas Old", "legacy", created_at=1000),
            app_event(self.alice, "org.atlas", "Atlas New", "current", created_at=2000),
            app_event(self.bob, "org.atlas", "Atlas Fork", "other author, same app id", created_at=1500),
        ])
        apps = self.apps(fake)
        self.assertEqual([(a["name"], a["npub"]) for a in apps],
                         [("Atlas Fork", npub_of(self.bob)), ("Atlas New", npub_of(self.alice))])
        self.assertEqual(self.ids(fake, "legacy"), [])  # the superseded event is not searched
        self.assertEqual(self.ids(fake, "current"), ["org.atlas"])
        self.assertEqual(apps[1]["created_at"], 2000)

    def test_platform_filter_default_explicit_and_any(self):
        fake = self.fake()
        fake.events.extend([
            app_event(self.alice, "a.arm", "Arm app"),
            app_event(self.alice, "a.x86", "X86 app", platforms=("android-x86_64",)),
            app_event(self.alice, "a.none", "No platform app", platforms=()),
        ])
        self.assertEqual(self.ids(fake), ["a.arm"])  # the default is android-arm64-v8a
        self.assertEqual(self.last_filter(fake), {"kinds": [32267], "limit": 100, "#f": ["android-arm64-v8a"]})
        self.assertEqual(self.ids(fake, "--platform", "android-x86_64"), ["a.x86"])
        self.assertEqual(self.last_filter(fake)["#f"], ["android-x86_64"])
        self.assertEqual(self.ids(fake, "--platform", "any"), ["a.arm", "a.none", "a.x86"])
        self.assertNotIn("#f", self.last_filter(fake))  # `any` drops the filter
        self.assertEqual(self.apps(fake, "--platform", "any")[2]["platforms"], ["android-x86_64"])

    def test_trusted_authors_come_first_then_name(self):
        fake = self.fake()
        self.assertEqual(run("key", "new")[0], 0)
        own = market.load_secret()
        fake.events.extend([
            app_event(self.bob, "org.alpha", "Alpha"),
            app_event(self.bob, "org.bravo", "Bravo"),
            app_event(self.alice, "org.zulu", "Zulu"),
            app_event(own, "org.mike", "mike"),
            app_event(market.new_secret(), "org.yankee", "Yankee"),
        ])
        apps = self.apps(fake)  # no trust list yet: your own key is the only root
        self.assertEqual([a["app_id"] for a in apps], ["org.mike", "org.alpha", "org.bravo", "org.yankee", "org.zulu"])
        self.assertEqual([a["trusted"] for a in apps], [True, False, False, False, False])
        self.assertEqual(run("trust", "add", npub_of(self.alice))[0], 0)
        apps = self.apps(fake)  # trusted first (your key, alice), each group by name, case-insensitively
        self.assertEqual([a["app_id"] for a in apps], ["org.mike", "org.zulu", "org.alpha", "org.bravo", "org.yankee"])
        self.assertEqual([a["trusted"] for a in apps], [True, True, False, False, False])
        self.assertEqual(self.ids(fake, "org.z"), ["org.zulu"])  # the text filter keeps the flags
        code, out, _ = self.search(fake)  # and the human output has the same order
        self.assertEqual(code, 0)
        self.assertEqual([line.split("  ")[0] for line in out.splitlines()],
                         ["mike", "Zulu", "Alpha", "Bravo", "Yankee"])

    def test_limit_is_asked_of_the_relay(self):
        fake = self.fake()
        fake.events.extend(app_event(self.alice, "org.app%d" % i, "App%d" % i, created_at=1000 * i)
                           for i in range(1, 6))
        self.assertEqual(self.ids(fake, "--limit", "2"), ["org.app4", "org.app5"])  # the two newest
        self.assertEqual(self.last_filter(fake)["limit"], 2)
        self.assertEqual(len(self.ids(fake)), 5)
        self.assertEqual(self.last_filter(fake)["limit"], 100)  # the default
        for bad in ("0", "-1", "many"):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                run("search", "--limit", bad, "--relay", fake.url)

    def test_human_output_one_line_per_app(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.maps.viewer", "Atlas", "Offline maps\nsecond line"))
        fake.events.append(app_event(self.alice, "org.bare", "Bare", None))
        with mock.patch.dict(os.environ, {"COLUMNS": "200"}):
            code, out, err = self.search(fake)
        self.assertEqual((code, err), (0, ""))
        short = npub_of(self.alice)[:16] + "..."
        self.assertEqual(out.splitlines(), ["Atlas  org.maps.viewer  %s  Offline maps" % short,
                                            "Bare  org.bare  %s" % short])
        self.assertEqual(len(npub_of(self.alice)[:16]), 16)

    def test_human_output_is_cut_to_the_terminal_width_and_is_safe(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.long", "Long one", "word " * 60))
        fake.events.append(app_event(self.bob, "org.evil", "Evil\x1b[31m", "x\x1b[2Jy"))
        with mock.patch.dict(os.environ, {"COLUMNS": "50"}):
            code, out, _ = self.search(fake)
        self.assertEqual(code, 0)
        lines = out.splitlines()
        self.assertEqual(len(lines), 2)
        self.assertTrue(all(len(line) <= 50 for line in lines), lines)
        long_line = next(line for line in lines if line.startswith("Long one"))
        self.assertEqual((len(long_line), long_line[-3:]), (50, "..."))
        self.assertNotIn("\x1b", out)  # untrusted names and summaries cannot drive the terminal

    def test_unreachable_relays(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.one", "One"))
        code, out, err = run("search", "--json", "--relay", fake.url, "--relay", self.dead_url(), "--timeout", "3")
        self.assertEqual(code, 0)
        self.assertEqual(json.loads(out)["relays"], 1)  # only the relay that answered
        self.assertEqual([a["app_id"] for a in json.loads(out)["apps"]], ["org.one"])
        self.assertIn("unreachable", err)
        code, out, err = run("search", "--json", "--relay", self.dead_url(), "--timeout", "3")
        self.assertEqual((code, out), (1, ""))  # no document at all when the command fails
        self.assertIn("no relay could be reached", err)

    def test_forged_events_from_a_relay_are_not_listed(self):
        fake = self.fake()
        good = app_event(self.alice, "org.good", "Good")
        fake.events.append(good)
        fake.always_send = [dict(good, content="tampered"), {"id": "nope"}]
        self.assertEqual(self.ids(fake), ["org.good"])

    def test_search_json_shape(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.maps.viewer", "Atlas", "Offline maps", license_id="MIT",
                                     created_at=1234, platforms=(PLATFORM, "android-x86_64")))
        code, out, err = self.search(fake, "--json")
        self.assertEqual((code, err), (0, ""))
        document = json.loads(out)
        self.assertEqual(document["relays"], 1)
        (app,) = document["apps"]
        self.assertEqual(set(app), APP_KEYS)
        self.assertEqual(app, {
            "app_id": "org.maps.viewer", "name": "Atlas", "summary": "Offline maps", "npub": npub_of(self.alice),
            "pubkey": nostr.pubkey_from_secret(self.alice).hex(), "trusted": False,
            "platforms": [PLATFORM, "android-x86_64"], "license": "MIT", "repository": None, "created_at": 1234})


class JsonCommandTests(SearchCase):
    def document(self, *argv):
        """Run a --json command that must succeed; stdout must be exactly one JSON document."""
        code, out, err = run(*argv)
        self.assertEqual(code, 0, err)
        self.assertTrue(out.endswith("\n"))
        return json.loads(out), err  # json.loads refuses anything else on stdout

    def test_key_show_json_has_npub_and_hex_and_never_the_secret(self):
        code, out, err = run("key", "show", "--json")
        self.assertEqual((code, out), (1, ""))  # no key: an error on stderr, no document
        self.assertIn("no key", err)
        run("key", "new")
        secret = (self.config / "revive-market" / "key").read_text(encoding="ascii").strip()
        document, err = self.document("key", "show", "--json")
        self.assertEqual(err, "")
        pub = nostr.pubkey_from_secret(bytes.fromhex(secret))
        self.assertEqual(document, {"npub": nostr.npub_encode(pub), "hex": pub.hex()})
        raw = run("key", "show", "--json")[1]
        self.assertNotIn(secret, raw)
        self.assertNotIn("nsec", raw)
        self.assertIn("npub:", run("key", "show")[1])  # the plain output is unchanged

    def test_trust_list_json(self):
        document, err = self.document("trust", "list", "--json")
        self.assertEqual(document, {"keys": [], "own": None})
        self.assertIn("no roots yet", err)
        self.assertEqual(run("trust", "add", npub_of(self.alice))[0], 0)
        self.assertEqual(run("trust", "add", nostr.pubkey_from_secret(self.bob).hex())[0], 0)
        document, err = self.document("trust", "list", "--json")
        self.assertEqual(err, "")
        self.assertEqual(document["own"], None)
        self.assertEqual(document["keys"], [
            {"npub": npub_of(s), "hex": nostr.pubkey_from_secret(s).hex()} for s in (self.alice, self.bob)])
        run("key", "new")
        own = nostr.pubkey_from_secret(market.load_secret())
        document, _ = self.document("trust", "list", "--json")
        self.assertEqual(document["own"], {"npub": nostr.npub_encode(own), "hex": own.hex()})
        self.assertEqual(len(document["keys"]), 2)  # your own key is not in the list, it is reported apart

    def test_fetch_json_prints_the_events_it_writes_and_nothing_else(self):
        fake = self.fake()
        events = make_events(self.alice, name="Café ☕ アプリ")
        fake.events.extend(events)
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "--json")
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out), events)
        self.assertTrue(out.isascii())  # safe on any console encoding
        self.assertIn("signed by", err)  # the human line is on stderr
        target = str(self.tmp / "fetched.json")
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "--json", "-o", target)
        self.assertEqual(code, 0, err)
        with open(target, encoding="utf-8") as f:
            written = json.load(f)
        self.assertEqual((json.loads(out), written), (events, events))  # the same array on stdout and in the file
        self.assertIn("wrote 3 events", err)
        code, out, _ = run("fetch", "com.example.app", "--relay", fake.url, "-o", target)
        self.assertEqual((code, out), (0, ""))  # without --json, -o still keeps stdout empty

    def test_fetch_json_with_two_authors_lists_them_on_stderr(self):
        fake = self.fake()
        fake.events.extend(make_events(self.alice, "1.0", name="Example") + make_events(self.bob, "2.0"))
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "--json")
        self.assertEqual((code, out), (1, ""))  # nothing on stdout: the user must choose with --author
        self.assertIn("--author", err)
        self.assertIn(npub_of(self.alice), err)
        self.assertIn(npub_of(self.bob), err)
        code, out, err = run("fetch", "com.example.app", "--relay", fake.url, "--json", "--author", npub_of(self.bob))
        self.assertEqual(code, 0, err)
        self.assertEqual(json.loads(out)[0]["pubkey"], nostr.pubkey_from_secret(self.bob).hex())

    def test_reviews_json(self):
        fake = self.fake()
        author_hex = nostr.pubkey_from_secret(self.alice).hex()
        fake.events.extend(make_events(self.alice))
        document, err = self.document("reviews", "com.example.app", "--author", npub_of(self.alice),
                                      "--relay", fake.url, "--json")
        self.assertEqual(set(document), {"score", "trusted", "second", "others", "author"})
        self.assertIsNone(document["score"])  # no roots, no reviews
        for name in ("trusted", "second", "others", "author"):
            self.assertEqual(document[name], {"count": 0, "mean": None, "reviews": []})
        self.assertIn("you have no roots yet", err)
        self.assertEqual(run("key", "new")[0], 0)
        me = nostr.pubkey_from_secret(market.load_secret())
        code, _, err = run("review", "com.example.app", "--author", npub_of(self.alice), "--rating", "4",
                           "--text", "solid\nsecond line", "--relay", fake.url)
        self.assertEqual(code, 0, err)
        wot = market.load_wot()
        stranger = market.new_secret()
        fake.events.append(nostr.sign_event(stranger, wot.KIND_COMMENT,
                                            wot.review_tags(author_hex, "com.example.app", 1), "bad", 5000))
        fake.events.append(nostr.sign_event(self.alice, wot.KIND_COMMENT,
                                            wot.review_tags(author_hex, "com.example.app", 5), "mine", 6000))
        document, err = self.document("reviews", "com.example.app", "--author", npub_of(self.alice),
                                      "--relay", fake.url, "--depth", "1", "--json")
        self.assertEqual(set(document), {"score", "trusted", "second", "others", "author"})
        self.assertEqual(document["score"], 4.0)  # the stranger and the author never count
        trusted = document["trusted"]
        self.assertEqual((trusted["count"], trusted["mean"]), (1, 4.0))
        (review,) = trusted["reviews"]
        self.assertEqual(set(review), {"npub", "rating", "text", "created_at"})
        self.assertEqual((review["npub"], review["rating"], review["text"]),
                         (nostr.npub_encode(me), 4, "solid\nsecond line"))  # the whole text, not the first line
        self.assertIsInstance(review["created_at"], int)
        self.assertEqual((document["second"]["count"], document["second"]["mean"]), (0, None))
        self.assertEqual((document["others"]["count"], document["others"]["mean"]), (1, 1.0))
        self.assertEqual(document["others"]["reviews"][0]["npub"], npub_of(stranger))
        self.assertEqual(document["author"]["reviews"][0]["text"], "mine")
        self.assertIn("score: 4.00 / 5", err)  # the human summary is on stderr

    def test_reviews_json_failure_leaves_stdout_empty(self):
        code, out, err = run("reviews", "com.example.app", "--author", npub_of(self.alice),
                             "--relay", self.dead_url(), "--timeout", "3", "--json")
        self.assertEqual((code, out), (1, ""))
        self.assertIn("no relay could be reached", err)


class LauncherTests(unittest.TestCase):
    def test_the_launcher_runs_the_module(self):
        """tools/market/revive-market is only a launcher: it must import revive_market.py next to it."""
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        done = subprocess.run([sys.executable, str(HERE / "revive-market"), "--help"], env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("usage: revive-market", done.stdout)
        self.assertIn("search", done.stdout)


if __name__ == "__main__":
    unittest.main()
