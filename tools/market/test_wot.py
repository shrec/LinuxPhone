"""Tests for wot.py and revive-market trust/review/reviews. Run: python tools/market/test_wot.py
Standard library only, no network: the relays are test_relay.FakeRelay on 127.0.0.1 (imported, not copied). The
unit tests of wot.py use plain dicts with random keys (no signatures); only the end-to-end test signs events."""
import os
import sys

sys.dont_write_bytecode = True  # before the imports below: nothing may leave a __pycache__ behind

import unittest  # noqa: E402
from pathlib import Path  # noqa: E402

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import test_relay  # noqa: E402  (the fake relay, run() and the revive-market loader live there)

nostr, market, run = test_relay.nostr, test_relay.market, test_relay.run
wot = test_relay.load("wot", HERE / "wot.py")

APP = "com.example.app"
OLD = 1700000000


def new_key():
    return os.urandom(32).hex()


def review_event(reviewer, rating, author, app_id=APP, created_at=OLD, text="", eid=None):
    """An unsigned review as a dict: parse_review does not check signatures (relay.py does)."""
    return {"id": eid or os.urandom(32).hex(), "pubkey": reviewer, "created_at": created_at, "kind": 1111,
            "tags": wot.review_tags(author, app_id, rating), "content": text, "sig": ""}


def review(reviewer, rating, created_at=OLD, eid=None):
    """A parsed review, as parse_reviews returns it."""
    return {"reviewer": reviewer, "rating": rating, "text": "", "created_at": created_at,
            "id": eid or os.urandom(32).hex()}


def follow_event(owner, follows, created_at=OLD, kind=3, extra=()):
    tags = [["p", k] for k in follows] + [list(t) for t in extra]
    return {"id": os.urandom(32).hex(), "pubkey": owner, "created_at": created_at, "kind": kind, "tags": tags,
            "content": "", "sig": ""}


class ReviewFormatTests(unittest.TestCase):
    def setUp(self):
        self.author = new_key()
        self.me = new_key()

    def test_review_tags_follow_nip22(self):
        where = "32267:%s:%s" % (self.author, APP)
        self.assertEqual(wot.review_tags(self.author, APP, 4),
                         [["A", where], ["K", "32267"], ["a", where], ["k", "32267"], ["P", self.author],
                          ["rating", "4"]])
        self.assertEqual(wot.coordinate(self.author.upper(), APP), where)  # the key is written in lowercase

    def test_review_tags_refuse_bad_input(self):
        for rating in (0, 6, -1, True, "3", 3.0, None):
            with self.assertRaises(ValueError, msg=repr(rating)):
                wot.review_tags(self.author, APP, rating)
        with self.assertRaises(ValueError):
            wot.review_tags("npub1xyz", APP, 3)
        with self.assertRaises(ValueError):
            wot.review_tags(self.author, "", 3)

    def test_a_valid_review(self):
        event = review_event(self.me, 5, self.author, text="works well", created_at=1234, eid="ab" * 32)
        self.assertEqual(wot.parse_review(event, self.author, APP),
                         {"reviewer": self.me, "rating": 5, "text": "works well", "created_at": 1234,
                          "id": "ab" * 32})
        event["content"] = ""  # the text may be empty
        self.assertEqual(wot.parse_review(event, self.author, APP)["text"], "")

    def test_every_rating_from_1_to_5_is_accepted(self):
        for rating in range(1, 6):
            self.assertEqual(wot.parse_review(review_event(self.me, rating, self.author), self.author, APP)["rating"],
                             rating)

    def test_bad_rating_values_are_ignored(self):
        for value in ("0", "6", "-1", " 3", "3 ", "+3", "03", "3.0", "three", "", "10", "٣", "5\n"):
            event = review_event(self.me, 3, self.author)
            event["tags"] = [t for t in event["tags"] if t[0] != "rating"] + [["rating", value]]
            self.assertIsNone(wot.parse_review(event, self.author, APP), repr(value))

    def test_a_missing_or_repeated_rating_tag_is_ignored(self):
        event = review_event(self.me, 3, self.author)
        event["tags"] = [t for t in event["tags"] if t[0] != "rating"]
        self.assertIsNone(wot.parse_review(event, self.author, APP))
        event["tags"] += [["rating", "4"], ["rating", "4"]]
        self.assertIsNone(wot.parse_review(event, self.author, APP))
        event["tags"] = event["tags"][:-1] + [["rating"]]  # one valid rating and one without a value
        self.assertIsNone(wot.parse_review(event, self.author, APP))

    def test_the_wrong_coordinate_is_ignored(self):
        other_author = new_key()
        for event in (review_event(self.me, 4, self.author, app_id="com.other.app"),
                      review_event(self.me, 4, other_author)):
            self.assertIsNone(wot.parse_review(event, self.author, APP))
        no_a = review_event(self.me, 4, self.author)
        no_a["tags"] = [t for t in no_a["tags"] if t[0] != "A"]
        self.assertIsNone(wot.parse_review(no_a, self.author, APP))
        twice = review_event(self.me, 4, self.author)
        twice["tags"].append(["A", "32267:%s:%s" % (other_author, APP)])
        self.assertIsNone(wot.parse_review(twice, self.author, APP))
        lower_only = review_event(self.me, 4, self.author)  # only the lowercase 'a': not a NIP-22 root address
        lower_only["tags"] = [["a" if t[0] == "A" else t[0]] + t[1:] for t in lower_only["tags"]]
        self.assertIsNone(wot.parse_review(lower_only, self.author, APP))

    def test_malformed_events_are_ignored(self):
        good = review_event(self.me, 4, self.author)
        bad = [None, [], "review", 7, {}, dict(good, kind=1), dict(good, kind=True), dict(good, content=None),
               dict(good, pubkey="zz"), dict(good, pubkey=None), dict(good, created_at="1"),
               dict(good, created_at=True), dict(good, id=None), dict(good, tags=None),
               dict(good, tags="rating"), dict(good, tags=[None, "A", 5, [], [5, 5]])]
        for event in bad:
            self.assertIsNone(wot.parse_review(event, self.author, APP), repr(event))
        junk = dict(good, tags=good["tags"] + [None, "x", [], [1, 2], ["rating", 5]])  # junk beside valid tags
        self.assertEqual(wot.parse_review(junk, self.author, APP)["rating"], 4)

    def test_only_the_newest_review_per_reviewer_counts(self):
        a, b = new_key(), new_key()
        events = [review_event(a, 1, self.author, created_at=100), review_event(a, 5, self.author, created_at=300),
                  review_event(a, 3, self.author, created_at=200), review_event(b, 2, self.author, created_at=50)]
        parsed = wot.parse_reviews(events, self.author, APP)
        self.assertEqual({r["reviewer"]: r["rating"] for r in parsed}, {a: 5, b: 2})
        self.assertEqual(len(parsed), 2)

    def test_on_a_tie_the_lowest_id_wins(self):
        a = new_key()
        events = [review_event(a, 1, self.author, eid="f" * 64), review_event(a, 2, self.author, eid="0" * 64),
                  review_event(a, 3, self.author, eid="a" * 64)]
        self.assertEqual(wot.parse_reviews(events, self.author, APP)[0]["rating"], 2)
        self.assertEqual(wot.parse_reviews(events[::-1], self.author, APP)[0]["rating"], 2)

    def test_a_malformed_newer_review_does_not_replace_a_valid_one(self):
        a = new_key()
        newer = review_event(a, 3, self.author, created_at=OLD + 10)
        newer["tags"] = [t for t in newer["tags"] if t[0] != "rating"] + [["rating", "9"]]
        parsed = wot.parse_reviews([review_event(a, 4, self.author), newer], self.author, APP)
        self.assertEqual([r["rating"] for r in parsed], [4])

    def test_reviews_of_other_apps_are_left_out(self):
        a = new_key()
        events = [review_event(a, 5, self.author, app_id="com.other.app"), review_event(a, 2, self.author)]
        self.assertEqual([r["rating"] for r in wot.parse_reviews(events, self.author, APP)], [2])


class FollowListTests(unittest.TestCase):
    def test_follow_list_parsing(self):
        owner, x, y = new_key(), new_key(), new_key()
        parsed = wot.parse_follow_list([follow_event(owner, [x, y.upper(), "zz", "12" * 31],
                                                     extra=[["p"], ["e", x], ["p", 7]])])
        self.assertEqual(parsed, {owner: frozenset([x, y])})  # bad keys and other tags are ignored

    def test_the_newest_list_of_an_author_wins(self):
        owner, x, y = new_key(), new_key(), new_key()
        events = [follow_event(owner, [x], created_at=100), follow_event(owner, [y], created_at=200),
                  follow_event(owner, [x, y], created_at=50)]
        self.assertEqual(wot.parse_follow_list(events), {owner: frozenset([y])})
        events.append(follow_event(owner, [], created_at=300))  # following nobody is a list too
        self.assertEqual(wot.parse_follow_list(events), {owner: frozenset()})

    def test_other_kinds_and_bad_events_are_ignored(self):
        owner, x = new_key(), new_key()
        events = [follow_event(owner, [x], kind=1), None, "x", {}, follow_event("zz", [x]),
                  dict(follow_event(owner, [x]), created_at="1"), dict(follow_event(owner, [x]), tags=None)]
        self.assertEqual(wot.parse_follow_list(events), {})


class ScoreTests(unittest.TestCase):
    def setUp(self):
        self.author, self.me, self.friend, self.fof = new_key(), new_key(), new_key(), new_key()

    def test_trusted_reviews_weigh_1_and_second_degree_half(self):
        stranger = new_key()
        reviews = [review(self.me, 5), review(self.friend, 3), review(self.fof, 1), review(stranger, 1)]
        result = wot.score(reviews, [self.me, self.friend], {self.me: [self.fof]})
        self.assertAlmostEqual(result["score"], (5 + 3 + 0.5 * 1) / 2.5)
        self.assertEqual((result["trusted"]["count"], result["second"]["count"], result["others"]["count"]),
                         (2, 1, 1))
        self.assertAlmostEqual(result["trusted"]["mean"], 4.0)
        self.assertAlmostEqual(result["second"]["mean"], 1.0)
        self.assertAlmostEqual(result["others"]["mean"], 1.0)
        self.assertEqual({r["reviewer"] for r in result["trusted"]["reviews"]}, {self.me, self.friend})

    def test_the_second_degree_alone_gives_its_mean(self):
        result = wot.score([review(self.fof, 2), review(new_key(), 5)], [self.me], {self.me: [self.fof]})
        self.assertAlmostEqual(result["score"], 2.0)
        self.assertEqual(result["trusted"], {"count": 0, "mean": None, "reviews": []})

    def test_others_never_enter_the_score(self):
        others = [review(new_key(), 1) for _ in range(5)]
        self.assertIsNone(wot.score(others, [self.me], {})["score"])
        result = wot.score(others + [review(self.me, 4)], [self.me], {})
        self.assertAlmostEqual(result["score"], 4.0)
        self.assertEqual(result["others"]["count"], 5)  # listed and counted
        self.assertEqual(len(result["others"]["reviews"]), 5)

    def test_nothing_to_weigh_gives_none(self):
        for reviews, roots in (([], []), ([], [self.me]), ([review(self.me, 5)], []),
                               ([review(new_key(), 5)], [self.me])):
            result = wot.score(reviews, roots, {})
            self.assertIsNone(result["score"])
            for name in ("trusted", "second", "others", "author"):
                self.assertIn(name, result)

    def test_the_app_authors_own_review_never_counts(self):
        reviews = [review(self.author, 5), review(self.me, 2)]
        result = wot.score(reviews, [self.me], {}, self.author)
        self.assertAlmostEqual(result["score"], 2.0)
        self.assertEqual([r["reviewer"] for r in result["author"]["reviews"]], [self.author])
        self.assertEqual(result["author"]["count"], 1)
        # not even when the author is a root, or followed by one
        result = wot.score(reviews, [self.me, self.author], {self.me: [self.author]}, self.author)
        self.assertAlmostEqual(result["score"], 2.0)
        self.assertEqual((result["trusted"]["count"], result["second"]["count"]), (1, 0))
        self.assertIsNone(wot.score([review(self.author, 5)], [self.author], {}, self.author)["score"])

    def test_only_the_roots_follow_lists_are_used(self):
        outsider = new_key()  # not a root: whom it follows earns nothing
        result = wot.score([review(self.fof, 5)], [self.me], {outsider: [self.fof]})
        self.assertIsNone(result["score"])
        self.assertEqual(result["others"]["count"], 1)
        result = wot.score([review(self.fof, 5)], [self.me], {self.me: [outsider]})  # follows are not transitive
        self.assertEqual(result["others"]["count"], 1)

    def test_a_root_that_is_also_followed_counts_once_with_weight_1(self):
        result = wot.score([review(self.friend, 4)], [self.me, self.friend], {self.me: [self.friend]})
        self.assertEqual((result["trusted"]["count"], result["second"]["count"]), (1, 0))
        self.assertAlmostEqual(result["score"], 4.0)

    def test_keys_are_compared_in_lowercase(self):
        result = wot.score([review(self.me, 3)], [self.me.upper()], {})
        self.assertEqual(result["trusted"]["count"], 1)

    def test_score_keeps_one_review_per_reviewer(self):
        result = wot.score([review(self.me, 1, created_at=10), review(self.me, 5, created_at=20)], [self.me], {})
        self.assertAlmostEqual(result["score"], 5.0)

    def test_fifty_fresh_keys_rating_1_do_not_move_the_score(self):
        honest = [review(self.me, 5), review(self.friend, 4)]
        roots, follows = [self.me], {self.me: [self.friend]}
        before = wot.score(honest, roots, follows, self.author)
        sybils = [review(new_key(), 1) for _ in range(50)]
        after = wot.score(honest + sybils, roots, follows, self.author)
        self.assertAlmostEqual(before["score"], (5 + 0.5 * 4) / 1.5)
        self.assertEqual(after["score"], before["score"])
        self.assertEqual((after["trusted"], after["second"]), (before["trusted"], before["second"]))
        self.assertEqual(after["others"]["count"], 50)
        self.assertAlmostEqual(after["others"]["mean"], 1.0)
        # the same through the parser: 50 signed-looking events in, the score unchanged
        events = [review_event(r["reviewer"], r["rating"], self.author) for r in honest]
        events += [review_event(s["reviewer"], 1, self.author) for s in sybils]
        parsed = wot.parse_reviews(events, self.author, APP)
        self.assertEqual(len(parsed), 52)
        self.assertAlmostEqual(wot.score(parsed, roots, follows, self.author)["score"], before["score"])
        # and with no roots at all the sybils still give nothing
        self.assertIsNone(wot.score(sybils, [], {}, self.author)["score"])


class TrustCase(test_relay.RelayTestCase):
    """The fake-relay test case brings a temporary XDG_CONFIG_HOME and the fake relay."""

    def own_key(self):
        market.write_key(market.key_path(), self.secret, False)
        return nostr.pubkey_from_secret(self.secret).hex()


class TrustListTests(TrustCase):
    def test_add_list_remove_round_trip(self):
        a, b = new_key(), new_key()
        npub_a = nostr.npub_encode(bytes.fromhex(a))
        code, out, err = run("trust", "list")
        self.assertEqual((code, err), (0, ""))
        self.assertIn("no roots yet", out)
        self.assertEqual(run("trust", "add", npub_a)[0], 0)
        self.assertEqual(run("trust", "add", b.upper())[0], 0)  # hex in any case, stored in lowercase
        text = market.trust_path().read_text(encoding="utf-8")
        self.assertEqual(text, a + "\n" + b + "\n")
        self.assertEqual(market.trust_path(), self.config / "revive-market" / "trust")
        code, out, _ = run("trust", "list")
        self.assertEqual(code, 0)
        self.assertIn(npub_a + "  " + a, out)
        self.assertIn(b, out)
        code, out, _ = run("trust", "add", a)  # again: no duplicate
        self.assertEqual(code, 0)
        self.assertIn("already trusted", out)
        self.assertEqual(market.read_trust(), [a, b])
        code, out, _ = run("trust", "remove", npub_a)
        self.assertEqual((code, market.read_trust()), (0, [b]))
        self.assertEqual(market.trust_path().read_text(encoding="utf-8"), b + "\n")
        code, _, err = run("trust", "remove", a)  # no longer there
        self.assertEqual(code, 1)
        self.assertIn("not in the trust list", err)
        self.assertEqual(run("trust", "remove", b)[0], 0)
        self.assertEqual(market.read_trust(), [])
        self.assertIn("no roots yet", run("trust", "list")[1])

    def test_bad_keys_are_refused(self):
        for bad in ("npub1notakey", "zz", "ab" * 31, "nsec1" + "q" * 58):
            code, _, err = run("trust", "add", bad)
            self.assertEqual(code, 1, bad)
            self.assertIn("npub1... or 64 hex", err)
        self.assertFalse(market.trust_path().exists())

    def test_the_file_keeps_comments_and_skips_bad_lines(self):
        a, b = new_key(), new_key()
        market.trust_path().parent.mkdir(parents=True)
        market.trust_path().write_text("# my friends\n%s  # alice\n\nnot a key\n%s" % (a, b), encoding="utf-8")
        code, _, err = run("trust", "list")
        self.assertEqual(code, 0)
        self.assertIn("line 4", err)  # reported, not fatal
        self.assertEqual(market.read_trust(), [a, b])
        c = new_key()
        self.assertEqual(run("trust", "add", c)[0], 0)  # the last line had no newline
        self.assertEqual(market.read_trust(), [a, b, c])
        self.assertEqual(run("trust", "remove", a)[0], 0)
        lines = market.trust_path().read_text(encoding="utf-8").splitlines()
        self.assertEqual(lines, ["# my friends", "", "not a key", b, c])  # the comment stays, alice's line goes

    def test_the_roots_are_the_list_plus_my_own_key(self):
        a = new_key()
        self.assertEqual(market.trust_roots(), [])
        run("trust", "add", a)
        self.assertEqual(market.trust_roots(), [a])
        mine = self.own_key()
        self.assertEqual(market.trust_roots(), [a, mine])
        run("trust", "add", mine)  # already a root: listed once
        self.assertEqual(market.trust_roots(), [a, mine])
        code, out, _ = run("trust", "list")
        self.assertEqual(code, 0)
        self.assertIn("your own key", out)


class ReviewCommandTests(TrustCase):
    def setUp(self):
        super().setUp()
        self.author_secret = market.new_secret()
        self.author = nostr.pubkey_from_secret(self.author_secret).hex()
        self.npub = nostr.npub_encode(bytes.fromhex(self.author))

    def reviews(self, *flags, relays):
        args = ["reviews", APP, "--author", self.npub, "--timeout", "5"]
        for fake in relays:
            args += ["--relay", fake.url]
        return run(*(args + list(flags)))

    def test_review_needs_a_key_a_valid_rating_and_a_relay(self):
        fake = self.fake()
        code, _, err = run("review", APP, "--author", self.npub, "--rating", "4", "--relay", fake.url)
        self.assertEqual(code, 1)
        self.assertIn("no key", err)
        self.own_key()
        for rating in ("0", "6", "x", "3.5"):
            with self.assertRaises(SystemExit):
                run("review", APP, "--author", self.npub, "--rating", rating, "--relay", fake.url)
        code, _, err = run("review", APP, "--author", "npub1bad", "--rating", "4", "--relay", fake.url)
        self.assertEqual(code, 1)
        self.assertEqual(fake.events, [])
        code, out, _ = run("review", APP, "--author", self.npub, "--rating", "4", "--relay", self.dead_url(),
                           "--timeout", "3")
        self.assertEqual(code, 1)  # nobody accepted it
        self.assertIn("unreachable", out)

    def test_review_then_reviews_end_to_end(self):
        fake = self.fake()
        mine = self.own_key()
        # 1. review: signed with my key and published like `publish`, one report line per relay
        code, out, err = run("review", APP, "--author", self.npub, "--rating", "4", "--text", "solid\nsecond line",
                             "--relay", fake.url)
        self.assertEqual(code, 0, err)
        self.assertEqual(len(out.splitlines()), 1)
        self.assertEqual(out.split()[:2], [fake.url, "review"])
        self.assertTrue(out.rstrip().endswith("accepted"))
        self.assertEqual(len(fake.events), 1)
        event = fake.events[0]
        self.assertEqual(nostr.check_event(event), [])
        self.assertEqual((event["kind"], event["pubkey"], event["content"]), (1111, mine, "solid\nsecond line"))
        self.assertEqual(event["tags"], wot.review_tags(self.author, APP, 4))
        self.assertEqual(sum(t[0] == "rating" for t in event["tags"]), 1)
        # 2. the others: a friend I trust, a friend of the friend, strangers, the author, a review of another app
        friend_secret, fof_secret = market.new_secret(), market.new_secret()
        friend = nostr.pubkey_from_secret(friend_secret).hex()
        fof = nostr.pubkey_from_secret(fof_secret).hex()
        npub_friend = nostr.npub_encode(bytes.fromhex(friend))
        where = wot.review_tags(self.author, APP, 1)

        def signed(secret, rating, text, created_at=OLD, tags=None):
            return nostr.sign_event(secret, 1111, tags or wot.review_tags(self.author, APP, rating), text, created_at)

        fake.events += [signed(friend_secret, 5, "gre\x1bat\nsecond"), signed(fof_secret, 2, "meh"),
                        signed(self.author_secret, 5, "mine is the best"),
                        nostr.sign_event(friend_secret, 3, [["p", fof], ["p", "nonsense"]], "", OLD),
                        signed(friend_secret, 3, "other app", OLD + 1, wot.review_tags(self.author, "com.other", 3))]
        fake.events += [signed(market.new_secret(), 1, "scam", OLD + 5) for _ in range(5)]
        self.assertEqual(run("trust", "add", npub_friend)[0], 0)
        # 3. depth 2: me 4 and friend 5 at weight 1, the friend's friend 2 at 0.5: 10 / 2.5
        code, out, err = self.reviews(relays=[fake])
        self.assertEqual(code, 0, err)
        self.assertIn("score: 4.00 / 5", out)
        self.assertIn("trusted (weight 1): 2 reviews, mean 4.50", out)
        self.assertIn("second-degree (weight 0.5): 1 review, mean 2.00", out)
        self.assertIn("others (not counted): 5 reviews, mean 1.00", out)
        self.assertIn("the app author's own review (not counted): 1 review, mean 5.00", out)
        self.assertIn("  %s  4  solid" % nostr.npub_encode(bytes.fromhex(mine)), out)  # npub, rating, first line
        self.assertNotIn("second line", out)
        self.assertIn("  %s  5  gre?at" % npub_friend, out)  # control characters never reach the terminal
        self.assertNotIn("\x1b", out)
        self.assertNotIn("other app", out)
        self.assertNotIn("scam", out)  # strangers are counted, not listed
        # the reviews that count were also asked for by name (strangers cannot push them out of the answer)
        asks = [m[2:] for m in fake.messages if m[0] == "REQ"]
        named = [f for filters in asks for f in filters if f.get("kinds") == [1111] and "authors" in f]
        self.assertTrue(named and {mine, friend, fof} <= set(named[0]["authors"]))
        # 4. depth 1: only my own keys; the friend's friend is just another stranger
        code, out, err = self.reviews("--depth", "1", relays=[fake])
        self.assertEqual(code, 0, err)
        self.assertIn("score: 4.50 / 5", out)
        self.assertIn("second-degree (weight 0.5): 0 reviews", out)
        self.assertIn("others (not counted): 6 reviews", out)
        # 5. the user removes a key from the list and the score follows
        self.assertEqual(run("trust", "remove", npub_friend)[0], 0)
        code, out, _ = self.reviews(relays=[fake])
        self.assertIn("score: 4.00 / 5 (weighted mean of 1 review: 1 trusted", out)
        # 6. a newer review of mine replaces the old one
        fake.events.append(signed(self.secret, 2, "changed my mind", OLD + 1000000000000))
        code, out, _ = self.reviews(relays=[fake])
        self.assertIn("score: 2.00 / 5", out)
        self.assertIn("changed my mind", out)

    def test_reviews_without_roots_say_so(self):
        fake = self.fake()
        stranger = market.new_secret()
        fake.events.append(nostr.sign_event(stranger, 1111, wot.review_tags(self.author, APP, 5), "great", OLD))
        code, out, err = self.reviews(relays=[fake])
        self.assertEqual(code, 0, err)
        self.assertIn("no roots yet", out)
        self.assertIn("score unavailable", out)
        self.assertIn("trust add", out)
        self.assertIn("others (not counted): 1 review, mean 5.00", out)
        self.assertNotIn("score:", out)
        self.own_key()  # with a key of my own there is a root, and nothing it has reviewed yet
        code, out, _ = self.reviews(relays=[fake])
        self.assertNotIn("no roots yet", out)
        self.assertIn("score: none yet", out)

    def test_reviews_with_no_reviews_and_with_no_relay(self):
        fake = self.fake()
        self.own_key()
        code, out, _ = self.reviews(relays=[fake])
        self.assertEqual(code, 0)
        self.assertIn("others (not counted): 0 reviews", out)
        code, _, err = run("reviews", APP, "--author", self.npub, "--relay", self.dead_url(), "--timeout", "3")
        self.assertEqual(code, 1)
        self.assertIn("no relay could be reached", err)
        with self.assertRaises(SystemExit):
            self.reviews("--depth", "3", relays=[fake])

    def test_forged_and_malformed_reviews_from_a_relay_do_not_count(self):
        fake = self.fake()
        mine = self.own_key()
        good = nostr.sign_event(self.secret, 1111, wot.review_tags(self.author, APP, 3), "ok", OLD)
        forged = dict(good, tags=wot.review_tags(self.author, APP, 5))  # changed after signing: the id breaks
        bad_rating = nostr.sign_event(market.new_secret(), 1111,
                                      wot.review_tags(self.author, APP, 3)[:-1] + [["rating", "9"]], "", OLD)
        fake.always_send = [forged, bad_rating]
        fake.events.append(good)
        code, out, err = self.reviews(relays=[fake])
        self.assertEqual(code, 0, err)
        self.assertIn("score: 3.00 / 5", out)
        self.assertIn("  %s  3  ok" % nostr.npub_encode(bytes.fromhex(mine)), out)
        self.assertIn("dropped", err)


if __name__ == "__main__":
    unittest.main()
