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

from test_relay import FakeRelay, RelayTestCase, make_events, market, matches, nostr, run  # noqa: E402

PLATFORM = market.PLATFORM
APP_KEYS = {"app_id", "name", "summary", "npub", "pubkey", "trusted", "platforms", "license", "repository",
            "created_at", "has_release"}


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


def release_event(secret, app_id, created_at=1700000000):
    """A signed release event (kind 30063) of `app_id`: its i tag names the app, as Zapstore's releases do."""
    return nostr.sign_event(secret, market.KIND_RELEASE, [["d", app_id + "@1.0"], ["i", app_id]], "", created_at)


class SearchFakeRelay(FakeRelay):
    """FakeRelay plus the two behaviours search cares about. `search_mode` is what a REQ whose filter has a "search"
    key gets: "ignore" (the key is ignored, the plain events come back), "closed" (CLOSED, like relay.damus.io and
    nos.lol) or "nip50" (the events whose app id, name or summary contains the text, newest first, up to the limit,
    like relay.zapstore.dev). `release_closed`: a REQ for release events (30063) gets CLOSED."""

    def __init__(self, search_mode="ignore", release_closed=False):
        self.search_mode, self.release_closed = search_mode, release_closed
        super().__init__()

    def _answer_req(self, conn, sub, filters):
        searching = [f for f in filters if "search" in f]
        if searching and self.search_mode == "closed" or (
                self.release_closed and any(market.KIND_RELEASE in f.get("kinds", ()) for f in filters)):
            self._send(conn, ["CLOSED", sub, "unsupported: filter contains unknown elements"])
        elif searching and self.search_mode == "nip50":
            sent = set()
            for flt in filters:
                needle = flt.get("search", "").casefold()
                found = sorted((e for e in self.events if matches(flt, e) and needle in " ".join(
                    t[1] for t in e["tags"] if t[0] in ("d", "name", "summary")).casefold()),
                    key=lambda e: (-e["created_at"], e["id"]))
                for event in found[:flt.get("limit", len(found))]:
                    if event["id"] not in sent:
                        sent.add(event["id"])
                        self._send(conn, ["EVENT", sub, event])
            self._send(conn, ["EOSE", sub])
        else:
            super()._answer_req(conn, sub, filters)


class SearchCase(RelayTestCase):
    show_all = True  # these tests list apps that have no release event: pass --all unless a class turns it off

    def setUp(self):
        super().setUp()
        self.alice, self.bob = market.new_secret(), market.new_secret()

    def fake(self, **options):
        fake = SearchFakeRelay(**options)
        self.addCleanup(fake.stop)
        return fake

    def search(self, fakes, *argv):
        """`search` on one fake relay or a list of them."""
        urls = [f.url for f in (fakes if isinstance(fakes, (list, tuple)) else [fakes])]
        relays = [a for url in urls for a in ("--relay", url)]
        return run("search", *argv, *(["--all"] if self.show_all else []), *relays, "--timeout", "3")

    def apps(self, fake, *argv):
        """The documented `apps` list of `search --json`, after checking stdout is one JSON document."""
        code, out, err = self.search(fake, "--json", *argv)
        self.assertEqual(code, 0, err)
        document = json.loads(out)
        self.assertEqual(set(document), {"relays", "apps"})
        return document["apps"]

    def ids(self, fake, *argv):
        return [a["app_id"] for a in self.apps(fake, *argv)]

    def reqs(self, fake):
        """Every REQ the fake relay received, in order: ["REQ", sub_id, filter, ...]."""
        return [m for m in fake.messages if m[0] == "REQ"]

    def filters(self, fake):
        """Every filter of every REQ the fake relay received, in order (app and search queries carry exactly one
        filter per REQ, release queries up to RELEASE_BATCH)."""
        return [f for m in self.reqs(fake) for f in m[2:]]

    def last_filter(self, fake):
        """The last plain app query (no search key, no release query)."""
        return [f for f in self.filters(fake) if f.get("kinds") == [market.KIND_APP] and "search" not in f][-1]

    def search_filters(self, fake):
        return [f for f in self.filters(fake) if "search" in f]

    def release_filters(self, fake):
        return [f for f in self.filters(fake) if f.get("kinds") == [market.KIND_RELEASE]]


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
        code, out, err = run("search", "--json", "--all", "--relay", fake.url, "--relay", self.dead_url(),
                             "--timeout", "3")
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
        fake.events.append(release_event(self.alice, "org.maps.viewer"))
        code, out, err = self.search(fake, "--json")
        self.assertEqual((code, err), (0, ""))
        document = json.loads(out)
        self.assertEqual(document["relays"], 1)
        (app,) = document["apps"]
        self.assertEqual(set(app), APP_KEYS)
        self.assertEqual(app, {
            "app_id": "org.maps.viewer", "name": "Atlas", "summary": "Offline maps", "npub": npub_of(self.alice),
            "pubkey": nostr.pubkey_from_secret(self.alice).hex(), "trusted": False,
            "platforms": [PLATFORM, "android-x86_64"], "license": "MIT", "repository": None, "created_at": 1234,
            "has_release": True})


class Nip50Tests(SearchCase):
    def test_the_search_filter_is_sent_only_with_text_and_as_its_own_req(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.maps.viewer", "Atlas"))
        self.ids(fake)
        self.assertEqual(self.search_filters(fake), [])  # no text, no search filter
        self.ids(fake, "")
        self.assertEqual(self.search_filters(fake), [])
        fake.messages.clear()
        self.ids(fake, "maps")
        self.assertEqual(self.search_filters(fake), [
            {"kinds": [32267], "limit": 100, "#f": [PLATFORM], "search": "maps"}])
        self.assertEqual(self.last_filter(fake), {"kinds": [32267], "limit": 100, "#f": [PLATFORM]})  # plain one
        reqs = [m for m in fake.messages if m[0] == "REQ"]
        self.assertTrue(all(len(m) == 3 for m in reqs))  # one filter per REQ: never combined
        self.assertEqual(len({m[1] for m in reqs}), len(reqs))
        fake.messages.clear()
        self.ids(fake, "maps", "--platform", "any", "--limit", "7")
        self.assertEqual(self.search_filters(fake), [{"kinds": [32267], "limit": 7, "search": "maps"}])

    def test_a_relay_that_answers_closed_to_the_search_still_gives_its_plain_results(self):
        fake = self.fake(search_mode="closed")  # like relay.damus.io and nos.lol
        fake.events.extend([app_event(self.alice, "org.maps.viewer", "Atlas"), app_event(self.alice, "org.x", "X")])
        code, out, err = self.search(fake, "--json", "maps")
        self.assertEqual((code, err), (0, ""))
        document = json.loads(out)
        self.assertEqual(document["relays"], 1)
        self.assertEqual([a["app_id"] for a in document["apps"]], ["org.maps.viewer"])
        self.assertEqual(len(self.search_filters(fake)), 1)  # it was asked, and refused

    def test_nip50_finds_an_app_older_than_the_newest_limit_events(self):
        fake = self.fake(search_mode="nip50")
        fake.events.append(app_event(self.alice, "dev.zapstore.app", "Zapstore", created_at=10))
        fake.events.extend(app_event(self.alice, "org.new%d" % i, "New%d" % i, created_at=1000 + i)
                           for i in range(3))
        self.assertEqual(self.ids(fake, "zapstore", "--limit", "2"), ["dev.zapstore.app"])
        closed = self.fake(search_mode="closed")  # the same relay without NIP-50 cannot see it
        closed.events.extend(fake.events)
        self.assertEqual(self.ids(closed, "zapstore", "--limit", "2"), [])

    def test_a_relay_that_ignores_search_changes_nothing(self):
        fake = self.fake(search_mode="ignore")  # answers the search filter with the unrelated apps
        fake.events.extend([app_event(self.alice, "org.maps.viewer", "Atlas"), app_event(self.alice, "org.x", "Zeta")])
        self.assertEqual(self.ids(fake, "atlas"), ["org.maps.viewer"])
        self.assertEqual(self.ids(fake, "nothing like it"), [])

    def test_the_events_of_both_queries_are_merged_without_duplicates(self):
        old_style, nip50 = self.fake(search_mode="closed"), self.fake(search_mode="nip50")
        shared = app_event(self.alice, "org.shared", "Shared maps")
        only_plain = app_event(self.alice, "org.plain", "Plain maps", created_at=2000)
        only_search = app_event(self.bob, "org.deep", "Deep maps", created_at=5)
        old_style.events.extend([shared, only_plain])
        nip50.events.extend([shared, only_search] + [app_event(self.bob, "org.f%d" % i, "F%d" % i, created_at=900 + i)
                                                     for i in range(3)])
        apps = self.apps([old_style, nip50], "maps", "--limit", "2")
        self.assertEqual(sorted(a["app_id"] for a in apps), ["org.deep", "org.plain", "org.shared"])
        self.assertEqual(len(apps), 3)  # `shared` came twice (and from two relays), listed once


class ReleaseTests(SearchCase):
    show_all = False

    def seed(self, fake):
        """alice: `org.a` with a release, `org.b` without; bob: `org.a` without a release."""
        fake.events.extend([
            app_event(self.alice, "org.a", "Alpha"), app_event(self.alice, "org.b", "Bravo"),
            app_event(self.bob, "org.a", "Alpha fork"),
            release_event(self.alice, "org.a"),
            release_event(self.bob, "org.other"),  # a release of another app does not count
            release_event(self.alice, "org.c"),
        ])

    def test_has_release_is_per_author_and_app(self):
        fake = self.fake()
        self.seed(fake)
        apps = self.apps(fake, "--all")
        self.assertEqual([(a["npub"], a["app_id"], a["has_release"]) for a in apps], [
            (npub_of(self.alice), "org.a", True), (npub_of(self.bob), "org.a", False),
            (npub_of(self.alice), "org.b", False)])

    def test_apps_without_a_release_are_hidden_unless_all(self):
        fake = self.fake()
        self.seed(fake)
        apps = self.apps(fake)
        self.assertEqual([(a["npub"], a["app_id"], a["has_release"]) for a in apps],
                         [(npub_of(self.alice), "org.a", True)])
        code, out, err = self.search(fake)
        self.assertEqual(code, 0)
        self.assertEqual(len(out.splitlines()), 1)
        self.assertIn("Alpha", out)
        self.assertNotIn("Bravo", out)
        self.assertIn("2 app(s) without a release hidden", err)
        code, out, err = self.search(fake, "--all")
        self.assertEqual((code, len(out.splitlines())), (0, 3))
        self.assertEqual(len(self.apps(fake, "--all")), 3)

    def test_one_release_query_with_the_listed_authors_and_apps(self):
        fake = self.fake()
        self.seed(fake)
        self.apps(fake, "--all")
        (flt,) = self.release_filters(fake)
        self.assertEqual(flt, {"kinds": [30063], "authors": sorted(nostr.pubkey_from_secret(s).hex()
                                                                    for s in (self.alice, self.bob)),
                               "#i": ["org.a", "org.b"]})
        fake.messages.clear()
        self.assertEqual(self.apps(fake, "--all", "nothing like it"), [])  # no app, so no release query
        self.assertEqual(self.release_filters(fake), [])

    def test_the_release_query_is_chunked(self):
        fake = self.fake()
        fake.events.extend(app_event(self.alice, "org.app%d" % i, "App%d" % i) for i in range(5))
        fake.events.append(release_event(self.alice, "org.app4"))
        with mock.patch.object(market, "RELEASE_CHUNK", 2):
            apps = self.apps(fake, "--all")
        filters = self.release_filters(fake)
        self.assertEqual([len(f["#i"]) for f in filters], [2, 2, 1])
        self.assertEqual(sorted(i for f in filters for i in f["#i"]), ["org.app%d" % i for i in range(5)])
        self.assertEqual({a["app_id"]: a["has_release"] for a in apps},
                         {"org.app%d" % i: i == 4 for i in range(5)})

    def release_reqs(self, fake):
        return [m for m in self.reqs(fake) if m[2].get("kinds") == [market.KIND_RELEASE]]

    def test_the_chunk_filters_travel_together_in_one_req(self):
        fake = self.fake()
        fake.events.extend(app_event(self.alice, "org.app%02d" % i, "App%d" % i) for i in range(25))
        fake.events.append(release_event(self.alice, "org.app24"))
        apps = self.apps(fake, "--all")  # 25 apps, 10 per chunk: 3 filters, all in one REQ
        (req,) = self.release_reqs(fake)
        self.assertEqual([len(f["#i"]) for f in req[2:]], [10, 10, 5])
        self.assertEqual({a["app_id"]: a["has_release"] for a in apps},
                         {"org.app%02d" % i: i == 24 for i in range(25)})

    def test_more_filters_than_a_batch_are_split_over_several_reqs(self):
        fake = self.fake()
        fake.events.extend(app_event(self.alice, "org.app%02d" % i, "App%d" % i) for i in range(7))
        fake.events.append(release_event(self.alice, "org.app06"))
        with mock.patch.object(market, "RELEASE_CHUNK", 1), mock.patch.object(market, "RELEASE_BATCH", 3):
            apps = self.apps(fake, "--all")
        self.assertEqual([len(m[2:]) for m in self.release_reqs(fake)], [3, 3, 1])  # 7 filters, at most 3 per REQ
        self.assertEqual({a["app_id"]: a["has_release"] for a in apps},
                         {"org.app%02d" % i: i == 6 for i in range(7)})
        self.assertEqual(market.RELEASE_BATCH, 5)  # the real limit, once the patch is gone

    def test_has_release_is_null_and_nothing_hidden_when_every_relay_failed_the_release_query(self):
        one, two = self.fake(release_closed=True), self.fake(release_closed=True)
        for fake in (one, two):
            self.seed(fake)
        apps = self.apps([one, two])  # no --all
        self.assertEqual(len(apps), 3)
        self.assertEqual([a["has_release"] for a in apps], [None, None, None])
        code, out, err = self.search([one, two])
        self.assertEqual((code, len(out.splitlines())), (0, 3))
        self.assertNotIn("hidden", err)

    def test_a_relay_that_failed_the_release_query_leaves_the_unseen_apps_unknown_and_shown(self):
        broken, good = self.fake(release_closed=True), self.fake()
        self.seed(broken)
        self.seed(good)
        apps = self.apps([broken, good])  # no --all: nothing may be hidden, the closed relay could hold the release
        self.assertEqual([(a["app_id"], a["has_release"]) for a in apps],
                         [("org.a", True), ("org.a", None), ("org.b", None)])
        self.assertEqual([a["has_release"] for a in self.apps([broken, good], "--all")], [True, None, None])
        code, out, err = self.search([broken, good])
        self.assertEqual((code, len(out.splitlines())), (0, 3))
        self.assertNotIn("hidden", err)
        only_broken = self.apps(broken)  # nobody answered: the release of the other relay is unknown
        self.assertEqual([a["has_release"] for a in only_broken], [None, None, None])

    def test_every_relay_answering_without_the_release_gives_false_and_hides_the_app(self):
        one, two = self.fake(), self.fake()
        self.seed(one)
        self.seed(two)
        apps = self.apps([one, two], "--all")  # both answered EOSE: no release means False
        self.assertEqual([(a["npub"], a["app_id"], a["has_release"]) for a in apps], [
            (npub_of(self.alice), "org.a", True), (npub_of(self.bob), "org.a", False),
            (npub_of(self.alice), "org.b", False)])
        self.assertEqual([(a["npub"], a["app_id"]) for a in self.apps([one, two])], [(npub_of(self.alice), "org.a")])
        code, out, err = self.search([one, two])
        self.assertEqual((code, len(out.splitlines())), (0, 1))
        self.assertIn("2 app(s) without a release hidden", err)

    def test_a_release_on_a_relay_that_answered_closed_is_not_counted(self):
        good, broken = self.fake(), self.fake(release_closed=True)
        self.seed(good)
        self.seed(broken)
        apps = {(a["npub"], a["app_id"]): a["has_release"] for a in self.apps([good, broken], "--all")}
        self.assertTrue(apps[(npub_of(self.alice), "org.a")])  # found on the relay that answered
        self.assertIsNone(apps[(npub_of(self.alice), "org.b")])  # the closed relay sent nothing: unknown, not False

    def test_the_release_chunk_is_small(self):
        self.assertEqual(market.RELEASE_CHUNK, 10)
        self.assertEqual(market.RELEASE_TRUNCATED, 200)

    def test_nothing_found_prints_no_app_found_but_everything_hidden_does_not(self):
        fake = self.fake()
        fake.events.append(app_event(self.alice, "org.b", "Bravo"))  # an app event, no release
        code, out, err = self.search(fake, "bravo")
        self.assertEqual((code, out), (0, ""))
        self.assertIn("1 app(s) without a release hidden", err)
        self.assertNotIn("no app found", err)
        code, out, err = self.search(fake, "--json", "bravo")
        self.assertEqual((code, json.loads(out)["apps"]), (0, []))
        self.assertNotIn("no app found", err)
        code, out, err = self.search(fake, "nothing like it")  # nothing found before hiding
        self.assertEqual((code, out), (0, ""))
        self.assertIn("no app found", err)
        self.assertNotIn("hidden", err)


class StubSession:
    """A relay session for market.gather: answers every query with `events` and ends it as `ended`."""

    def __init__(self, events, ended="eose", url="ws://stub"):
        self.events, self.ended, self.url = events, ended, url
        self.dropped, self.notice = 0, None

    def query(self, filters):
        return list(self.events)


class TruncatedReleaseTests(unittest.TestCase):
    """A release answer that may be cut short must not make an unseen app look release-less (it would be hidden)."""

    def setUp(self):
        self.alice = market.new_secret()
        self.pub = nostr.pubkey_from_secret(self.alice).hex()

    def apps(self, *app_ids):
        return [{"app_id": i, "pubkey": self.pub} for i in app_ids]

    def mark(self, session, apps):
        market.mark_releases([session], apps)
        return {a["app_id"]: a["has_release"] for a in apps}

    def test_a_normal_small_answer_gives_false_for_unseen_apps(self):
        session = StubSession([release_event(self.alice, "org.a")])
        self.assertEqual(self.mark(session, self.apps("org.a", "org.b")), {"org.a": True, "org.b": False})

    def test_an_answer_of_release_truncated_events_leaves_unseen_apps_unknown(self):
        events = [nostr.sign_event(self.alice, market.KIND_RELEASE, [["d", "org.a@%d" % i], ["i", "org.a"]], "",
                                   1700000000 + i) for i in range(market.RELEASE_TRUNCATED)]
        self.assertEqual(self.mark(StubSession(events), self.apps("org.a", "org.b")),
                         {"org.a": True, "org.b": None})
        self.assertEqual(self.mark(StubSession(events[:-1]), self.apps("org.a", "org.b")),
                         {"org.a": True, "org.b": False})  # one below the threshold is still a normal answer

    def test_an_answer_that_ended_with_limit_leaves_unseen_apps_unknown(self):
        session = StubSession([release_event(self.alice, "org.a")], ended="limit")
        self.assertEqual(self.mark(session, self.apps("org.a", "org.b")), {"org.a": True, "org.b": None})

    def test_only_the_cut_chunk_is_unknown(self):
        session = StubSession([release_event(self.alice, "org.a")])
        calls = []
        real_query = session.query

        def query(filters):
            calls.append(filters)
            session.ended = "limit" if len(calls) == 1 else "eose"
            return real_query(filters)

        session.query = query
        with mock.patch.object(market, "RELEASE_CHUNK", 2), mock.patch.object(market, "RELEASE_BATCH", 1):
            result = self.mark(session, self.apps("org.a", "org.b", "org.c", "org.d"))
        self.assertEqual(len(calls), 2)  # two chunks, one per REQ here: the first REQ was cut, the second was not
        self.assertEqual(result, {"org.a": True, "org.b": None, "org.c": False, "org.d": False})

    def test_chunks_in_one_req_share_its_ending(self):
        session = StubSession([release_event(self.alice, "org.a")], ended="limit")
        with mock.patch.object(market, "RELEASE_CHUNK", 2):  # both chunks ride in the one REQ that was cut
            result = self.mark(session, self.apps("org.a", "org.b", "org.c", "org.d"))
        self.assertEqual(result, {"org.a": True, "org.b": None, "org.c": None, "org.d": None})

    def test_the_truncation_count_only_counts_the_events_of_the_chunk(self):
        def releases(app_id, n):
            return [nostr.sign_event(self.alice, market.KIND_RELEASE, [["d", "%s@%d" % (app_id, i)], ["i", app_id]],
                                     "", 1700000000 + i) for i in range(n)]

        with mock.patch.object(market, "RELEASE_CHUNK", 2), mock.patch.object(market, "RELEASE_TRUNCATED", 3):
            # two chunks (a, b) and (c, d) in one REQ; 2 + 2 events come back: 4 in all, but 2 for each chunk
            session = StubSession(releases("org.a", 2) + releases("org.c", 2))
            self.assertEqual(self.mark(session, self.apps("org.a", "org.b", "org.c", "org.d")),
                             {"org.a": True, "org.b": False, "org.c": True, "org.d": False})
            # 3 events for the first chunk reach the threshold: its unseen app is unknown, the other chunk's is not
            session = StubSession(releases("org.a", 3) + releases("org.c", 1))
            self.assertEqual(self.mark(session, self.apps("org.a", "org.b", "org.c", "org.d")),
                             {"org.a": True, "org.b": None, "org.c": True, "org.d": False})

    def test_no_relay_answering_the_req_leaves_every_chunk_unknown(self):
        session = StubSession([release_event(self.alice, "org.a")], ended="closed")
        with mock.patch.object(market, "RELEASE_CHUNK", 2):
            result = self.mark(session, self.apps("org.b", "org.c", "org.d"))
        self.assertEqual(result, {"org.b": None, "org.c": None, "org.d": None})

    def mark_all(self, sessions, apps):
        with contextlib.redirect_stderr(io.StringIO()):  # gather reports a failed relay on stderr
            market.mark_releases(sessions, apps)
        return {a["app_id"]: a["has_release"] for a in apps}

    def test_one_relay_answers_without_the_release_and_one_fails_the_app_is_unknown(self):
        failing = StubSession([], url="ws://failing")

        def query(filters):
            raise market.load_relay().RelayError("wss://failing: the connection is closed")

        failing.query = query
        answers = StubSession([release_event(self.alice, "org.a")], url="ws://answers")
        # the relay that answered EOSE without org.b says nothing: only the failed relay could confirm it
        self.assertEqual(self.mark_all([answers, failing], self.apps("org.a", "org.b")),
                         {"org.a": True, "org.b": None})
        for ended in ("closed", "timeout"):  # a relay that was closed or timed out is no answer either
            self.assertEqual(self.mark_all([answers, StubSession([], ended=ended, url="ws://x")],
                                           self.apps("org.a", "org.b")), {"org.a": True, "org.b": None})

    def test_both_relays_answering_without_the_release_give_false(self):
        one, two = StubSession([], url="ws://one"), StubSession([release_event(self.alice, "org.a")], url="ws://two")
        self.assertEqual(self.mark_all([one, two], self.apps("org.a", "org.b")), {"org.a": True, "org.b": False})
        self.assertEqual(self.mark_all([one, StubSession([], url="ws://three")], self.apps("org.b")),
                         {"org.b": False})

    def test_one_relay_cutting_its_answer_short_leaves_the_app_unknown(self):
        one = StubSession([], url="ws://one")
        two = StubSession([release_event(self.alice, "org.a")], ended="limit", url="ws://two")
        self.assertEqual(self.mark_all([one, two], self.apps("org.a", "org.b")), {"org.a": True, "org.b": None})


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
