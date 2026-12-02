"""Tests for revive-market and nostr.py. Run: python tools/market/test_market.py
Standard library only, no network; the APK is built in memory like in tools/revive-port/test_revive_port.py."""
import contextlib
import copy
import csv
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import uuid
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


nostr = load("nostr", HERE / "nostr.py")
market = load("revive_market", HERE / "revive_market.py")
port_tests = load("test_revive_port_helpers", HERE.parent / "revive-port" / "test_revive_port.py")

KNOWN_HEX = "3bf0c63fcb93463407af97a5e5ee64fa883d107ef9e558472c4eb9aaaefa459d"  # NIP-19 spec examples
KNOWN_NPUB = "npub180cvv07tjdrrgpa0j7j7tmnyl2yr6yr7l8j4s3evf6u64th6gkwsyjh6w6"
KNOWN_NSEC_HEX = "67dea2ed018072d675f5415ecfaed7d2597555e202d85b3d65ea4e58d2d92ffa"
KNOWN_NSEC = "nsec1vl029mgpspedva04g90vltkh6fvh240zqtv9k0t9af8935ke9laqsnlfe5"


CERT_A, CERT_B, sha = port_tests.CERT_A, port_tests.CERT_B, port_tests.sha  # DER blobs standing in for certificates


def make_apk(path, version="1.2.3", code=7, padding=b"", certs=()):
    """An APK; each of `certs` (DER) becomes one signer of a v2 signing block, none leaves it unsigned."""
    manifest = ("manifest", {"package": "com.example.app", "android:versionCode": code,
                             "android:versionName": version}, [
        ("uses-sdk", {"android:minSdkVersion": 21, "android:targetSdkVersion": 33}, []),
        ("application", {"android:label": "Example App"}, []),
    ])
    entries = {"AndroidManifest.xml": port_tests.build_axml(manifest), "classes.dex": b"dex\n035\0" + padding}
    blocks = {port_tests.rp.SIG_BLOCK_V2: port_tests.scheme_value([[c] for c in certs])} if certs else {}
    with open(path, "wb") as f:
        f.write(port_tests.signed_apk(blocks, base=entries))


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = market.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class Bip340Tests(unittest.TestCase):
    def test_every_vector(self):
        with open(HERE / "bip340-test-vectors.csv", encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f))
        self.assertGreaterEqual(len(rows), 19)
        for row in rows:
            with self.subTest(index=row["index"], comment=row["comment"]):
                pub = bytes.fromhex(row["public key"])
                msg = bytes.fromhex(row["message"])
                sig = bytes.fromhex(row["signature"])
                if row["secret key"]:
                    secret = bytes.fromhex(row["secret key"])
                    self.assertEqual(nostr.pubkey_from_secret(secret), pub)
                    self.assertEqual(nostr.schnorr_sign(msg, secret, bytes.fromhex(row["aux_rand"])), sig)
                self.assertEqual(nostr.schnorr_verify(msg, pub, sig), row["verification result"] == "TRUE")

    def test_random_aux_rand_signatures_verify(self):
        secret = bytes.fromhex(KNOWN_NSEC_HEX)
        pub = nostr.pubkey_from_secret(secret)
        a, b = nostr.schnorr_sign(b"hello", secret), nostr.schnorr_sign(b"hello", secret)
        self.assertNotEqual(a, b)  # fresh aux_rand each time
        self.assertTrue(nostr.schnorr_verify(b"hello", pub, a) and nostr.schnorr_verify(b"hello", pub, b))
        self.assertFalse(nostr.schnorr_verify(b"hellp", pub, a))

    def test_bad_secret_keys(self):
        for bad in (bytes(32), b"\xff" * 32, b"\x01" * 31):
            with self.assertRaises(ValueError):
                nostr.pubkey_from_secret(bad)


class Nip19Tests(unittest.TestCase):
    def test_known_keys(self):
        self.assertEqual(nostr.npub_encode(bytes.fromhex(KNOWN_HEX)), KNOWN_NPUB)
        self.assertEqual(nostr.npub_decode(KNOWN_NPUB), bytes.fromhex(KNOWN_HEX))
        self.assertEqual(nostr.nsec_encode(bytes.fromhex(KNOWN_NSEC_HEX)), KNOWN_NSEC)
        self.assertEqual(nostr.nsec_decode(KNOWN_NSEC), bytes.fromhex(KNOWN_NSEC_HEX))

    def test_round_trip(self):
        for _ in range(20):
            raw = os.urandom(32)
            self.assertEqual(nostr.npub_decode(nostr.npub_encode(raw)), raw)
            self.assertEqual(nostr.nsec_decode(nostr.nsec_encode(raw)), raw)

    def test_rejects_garbage(self):
        broken = KNOWN_NPUB[:-1] + ("q" if KNOWN_NPUB[-1] != "q" else "p")
        for bad in (broken, KNOWN_NSEC, KNOWN_NPUB.upper()[:5] + KNOWN_NPUB[5:], "npub1", "", KNOWN_HEX):
            with self.assertRaises(ValueError, msg=bad):
                nostr.npub_decode(bad)


class EventTests(unittest.TestCase):
    def test_event_id_is_the_nip01_hash(self):
        pub = "ab" * 32
        tags = [["d", "café"], ["t", 'quote"s']]
        expected = '[0,"%s",1700000000,1,[["d","café"],["t","quote\\"s"]],"line\\nbreak ✓"]' % pub
        self.assertEqual(nostr.serialize_event(pub, 1700000000, 1, tags, "line\nbreak ✓"),
                         expected.encode("utf-8"))  # no \u escapes, no spaces
        self.assertEqual(nostr.event_id(pub, 1700000000, 1, tags, "line\nbreak ✓"),
                         hashlib.sha256(expected.encode("utf-8")).hexdigest())
        self.assertEqual(nostr.event_id(pub, 1700000000, 1, tags, "line\nbreak ✓"),
                         nostr.event_id(pub, 1700000000, 1, tags, "line\nbreak ✓"))

    def test_sign_and_verify(self):
        secret = bytes.fromhex(KNOWN_NSEC_HEX)
        event = nostr.sign_event(secret, 1, [["t", "x"]], "hi", created_at=1700000000)
        self.assertEqual(event["pubkey"], nostr.pubkey_from_secret(secret).hex())
        self.assertEqual(nostr.check_event(event), [])
        for key, value in (("content", "ho"), ("tags", [["t", "y"]]), ("kind", 2), ("created_at", 1)):
            changed = dict(event, **{key: value})
            self.assertTrue(nostr.check_event(changed), key)
        self.assertFalse(nostr.verify_event(dict(event, sig="00" * 64)))
        self.assertFalse(nostr.verify_event({"id": 1}))
        self.assertFalse(nostr.verify_event("not an event"))


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.gettempdir()) / ("revive-market-test-" + uuid.uuid4().hex)
        os.mkdir(str(self.tmp))  # plain mkdir: tempfile.mkdtemp can spin forever under a restrictive sandbox
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        patcher = mock.patch.dict(os.environ, {"XDG_CONFIG_HOME": str(self.tmp / "config")})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.apk = str(self.tmp / "example.apk")
        make_apk(self.apk)
        self.out = str(self.tmp / "release.json")
        code, out, _ = run("key", "new")
        self.assertEqual(code, 0)
        self.npub = out.strip().splitlines()[-1]
        self.secret = market.load_secret()

    def release(self, *extra):
        code, _, err = run("release", self.apk, "--url", "https://example.org/example.apk", "-o", self.out, *extra)
        self.assertEqual(code, 0, err)
        with open(self.out, encoding="utf-8") as f:
            return json.load(f)

    def problems(self, events, apk=None):
        return market.verify_events(events, apk)

    def assertProblem(self, problems, text):
        self.assertTrue(any(text in p for p in problems), "%r not in %r" % (text, problems))

    def resign(self, event, secret=None, **changes):
        fields = dict(kind=event["kind"], tags=event["tags"], content=event["content"],
                      created_at=event["created_at"])
        fields.update(changes)
        return nostr.sign_event(secret or self.secret, fields["kind"], fields["tags"], fields["content"],
                                fields["created_at"])

    # ------------------------------------------------------------ keys

    def test_key_file_and_show(self):
        path = market.key_path()
        self.assertEqual(path, self.tmp / "config" / "revive-market" / "key")
        if os.name == "posix":
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        secret_hex = path.read_text().strip()
        self.assertEqual(len(secret_hex), 64)
        code, out, err = run("key", "show")
        self.assertEqual(code, 0)
        self.assertIn(self.npub, out)
        self.assertIn(nostr.pubkey_from_secret(bytes.fromhex(secret_hex)).hex(), out)
        self.assertNotIn(secret_hex, out + err)
        self.assertNotIn(nostr.nsec_encode(bytes.fromhex(secret_hex)), out + err)

    def test_key_new_refuses_to_overwrite(self):
        path = market.key_path()
        before = path.read_text()
        code, out, err = run("key", "new")
        self.assertEqual(code, 1)
        self.assertIn("--force", err)
        self.assertEqual(path.read_text(), before)
        code, out, err = run("key", "new", "--force")
        self.assertEqual(code, 0)
        self.assertNotEqual(path.read_text(), before)
        self.assertNotIn(path.read_text().strip(), out + err)
        if os.name == "posix":
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)

    def test_release_needs_a_key(self):
        market.key_path().unlink()
        code, _, err = run("release", self.apk, "--url", "https://x")
        self.assertEqual(code, 1)
        self.assertIn("key new", err)

    # ------------------------------------------------------------ release / verify

    def test_round_trip_and_exact_tags(self):
        events = self.release("--summary", "A test app", "--license", "MIT",
                              "--repository", "https://example.org/src", "--name", "Example")
        asset, release, app = events
        self.assertEqual([e["kind"] for e in events], [3063, 30063, 32267])
        with open(self.apk, "rb") as f:
            data = f.read()
        self.assertEqual(asset["tags"], [
            ["i", "com.example.app"], ["x", hashlib.sha256(data).hexdigest()], ["version", "1.2.3"],
            ["f", "android-arm64-v8a"], ["url", "https://example.org/example.apk"],
            ["m", "application/vnd.android.package-archive"], ["size", str(len(data))],
            ["version_code", "7"], ["filename", "example.apk"], ["min_platform_version", "21"]])
        self.assertEqual(asset["content"], "")
        self.assertFalse(market.tag_values(asset, "d"))
        self.assertEqual(release["tags"], [["d", "com.example.app@1.2.3"], ["i", "com.example.app"],
                                           ["version", "1.2.3"], ["c", "main"], ["e", asset["id"]]])
        self.assertEqual(app["tags"], [["d", "com.example.app"], ["name", "Example"], ["f", "android-arm64-v8a"],
                                       ["summary", "A test app"], ["license", "MIT"],
                                       ["repository", "https://example.org/src"]])
        self.assertEqual({e["pubkey"] for e in events}, {nostr.npub_decode(self.npub).hex()})
        self.assertEqual(self.problems(events, self.apk), [])
        code, out, err = run("verify", self.out)
        self.assertEqual((code, err), (0, ""))
        self.assertIn("com.example.app@1.2.3", out)
        self.assertEqual(run("verify", self.out, "--apk", self.apk)[0], 0)

    def test_name_defaults_to_the_manifest_label_and_channel_is_set(self):
        events = self.release("--channel", "beta")
        self.assertEqual(market.tag_values(events[2], "name"), ["Example App"])
        self.assertEqual(market.tag_values(events[1], "c"), ["beta"])
        self.assertEqual(market.tag_values(events[2], "summary"), [])  # optional tags only when given

    def test_a_file_that_is_not_an_apk(self):
        bad = self.tmp / "bad.apk"
        bad.write_bytes(b"not a zip")
        code, _, err = run("release", str(bad), "--url", "https://x")
        self.assertEqual(code, 1)
        self.assertIn("cannot read the manifest", err)

    # ------------------------------------------------------------ signing certificate

    def apk_with(self, name, *certs, padding=b""):
        """An APK in the temporary folder with one v2 signer per certificate (none: unsigned)."""
        path = str(self.tmp / name)
        make_apk(path, padding=padding, certs=certs)
        return path

    def reasset(self, events, edit):
        """The release with the asset's tags run through `edit` by hand and everything re-signed (ids change)."""
        asset, release, app = events
        asset2 = self.resign(asset, tags=edit([list(t) for t in asset["tags"]]))
        tags = [["e", asset2["id"]] if t[0] == "e" else t for t in release["tags"]]
        return [asset2, self.resign(release, tags=tags), app]

    def describing(self, path):
        """edit() for reasset: the asset's x and size tags describe the file at `path`."""
        digest, size = market.file_digest(path)
        return lambda tags: [["x", digest] if t[0] == "x" else ["size", str(size)] if t[0] == "size" else t
                             for t in tags]

    def test_release_writes_one_certificate_tag_per_signer(self):
        make_apk(self.apk, certs=(CERT_A,))
        asset = self.release()[0]
        self.assertEqual(market.tag_values(asset, "apk_certificate_hash"), [sha(CERT_A)])
        self.assertEqual(asset["tags"][-1], ["apk_certificate_hash", sha(CERT_A)])
        make_apk(self.apk, certs=(CERT_A, CERT_B))
        asset = self.release()[0]
        self.assertEqual(market.tag_values(asset, "apk_certificate_hash"), [sha(CERT_A), sha(CERT_B)])
        self.assertEqual(nostr.check_event(asset), [])

    def test_an_unsigned_apk_gets_no_certificate_tag(self):
        code, _, err = run("release", self.apk, "--url", "https://example.org/example.apk", "-o", self.out)
        self.assertEqual(code, 0, err)
        self.assertIn("apk_certificate_hash", err)  # told, not failed
        with open(self.out, encoding="utf-8") as f:
            self.assertEqual(market.tag_values(json.load(f)[0], "apk_certificate_hash"), [])

    def test_verify_passes_when_the_certificate_matches(self):
        make_apk(self.apk, certs=(CERT_A,))
        events = self.release()
        self.assertEqual(self.problems(events, self.apk), [])
        code, out, err = run("verify", self.out, "--apk", self.apk)
        self.assertEqual((code, err), (0, ""))
        self.assertIn("matches", out)
        self.assertIn(sha(CERT_A), out)

    def test_verify_fails_when_the_certificate_differs(self):
        events = self.release_for_signed(CERT_A)
        other = self.apk_with("other.apk", CERT_B, padding=b"x")  # another key, so other bytes
        edited = self.reasset(events, self.describing(other))  # x and size now fit `other`: only the key differs
        self.assertEqual(self.problems(edited), [])
        problems = self.problems(edited, other)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(sha(CERT_A), problems[0])  # names both
        self.assertIn(sha(CERT_B), problems[0])
        code, out, err = run("verify", self.save(edited), "--apk", other)
        self.assertEqual(code, 1)
        self.assertIn("FAIL: APK signing certificate", err)
        self.assertNotIn("OK", out)

    def test_every_certificate_tag_must_be_among_the_apks(self):
        both = self.apk_with("both.apk", CERT_A, CERT_B)
        only_a = self.apk_with("only-a.apk", CERT_A, padding=b"x")
        events = self.release_for_signed(CERT_A, CERT_B)
        self.assertEqual(self.problems(events, both), [])
        problems = self.problems(self.reasset(events, self.describing(only_a)), only_a)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(sha(CERT_B), problems[0])
        # the APK may have more signers than the asset names
        events = self.release_for_signed(CERT_A)
        self.assertEqual(self.problems(self.reasset(events, self.describing(both)), both), [])

    def test_an_apk_without_a_readable_certificate_fails_when_the_asset_names_one(self):
        events = self.release_for_signed(CERT_A)
        unsigned = self.apk_with("unsigned.apk", padding=b"y")
        problems = self.problems(self.reasset(events, self.describing(unsigned)), unsigned)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("none readable", problems[0])
        self.assertIn(sha(CERT_A), problems[0])

    def test_no_certificate_tag_is_information_only(self):
        events = self.release()  # the unsigned APK: no tag
        self.assertEqual(market.tag_values(events[0], "apk_certificate_hash"), [])
        notes = []
        self.assertEqual(market.verify_events(events, self.apk, notes), [])
        self.assertEqual(len(notes), 1)
        self.assertIn("no apk_certificate_hash tag", notes[0])
        code, out, err = run("verify", self.out, "--apk", self.apk)
        self.assertEqual((code, err), (0, ""))
        self.assertIn("note: the asset has no apk_certificate_hash tag", out)
        # a signed APK against an asset without the tag: the same line, still no failure
        signed = self.apk_with("signed.apk", CERT_B, padding=b"z")
        edited = self.reasset(events, self.describing(signed))
        self.assertEqual(self.problems(edited, signed), [])

    def test_a_malformed_certificate_tag_is_a_problem(self):
        events = self.release_for_signed(CERT_A)
        for bad in ("ABC", sha(CERT_A).upper(), sha(CERT_A)[:-1], ""):
            edited = self.reasset(events, lambda tags: tags + [["apk_certificate_hash", bad]])
            self.assertProblem(self.problems(edited), "not a lowercase sha256 hex")

    def release_for_signed(self, *certs):
        make_apk(self.apk, certs=certs)
        return self.release()

    # ------------------------------------------------------------ negative cases

    def test_tampered_content(self):
        events = self.release()
        events[2]["content"] = "buy my coin"
        self.assertProblem(self.problems(events), "id does not match")
        self.assertEqual(run("verify", self.save(events))[0], 1)

    def test_tampered_tag(self):
        events = self.release()
        events[1]["tags"][3] = ["c", "stable"]
        self.assertProblem(self.problems(events), "id does not match")

    def test_wrong_pubkey(self):
        events = self.release()
        other = os.urandom(32)
        forged = copy.deepcopy(events)
        forged[2]["pubkey"] = nostr.pubkey_from_secret(other).hex()  # claims another author, same signature
        self.assertProblem(self.problems(forged), "id does not match")
        mixed = copy.deepcopy(events)
        mixed[2] = self.resign(events[2], secret=other)  # a valid event, but not by the same developer
        self.assertProblem(self.problems(mixed), "different keys")
        self.assertEqual(run("verify", self.save(mixed))[0], 1)

    def test_swapped_signature(self):
        events = self.release()
        events[0]["sig"], events[1]["sig"] = events[1]["sig"], events[0]["sig"]
        self.assertProblem(self.problems(events), "signature is not valid")

    def test_asset_hash_mismatch_with_apk(self):
        events = self.release()
        other = str(self.tmp / "other.apk")
        make_apk(other, padding=b"changed")
        self.assertProblem(self.problems(events, other), "sha256")
        self.assertProblem(self.problems(events, other), "size")
        code, _, err = run("verify", self.out, "--apk", other)
        self.assertEqual(code, 1)
        self.assertIn("sha256", err)
        self.assertEqual(self.problems(events, self.apk), [])

    def test_release_e_tag_missing_or_wrong(self):
        events = self.release()
        without = copy.deepcopy(events)
        without[1] = self.resign(events[1], tags=[t for t in events[1]["tags"] if t[0] != "e"])
        self.assertProblem(self.problems(without), "missing tag 'e'")
        wrong = copy.deepcopy(events)
        wrong[1] = self.resign(events[1], tags=[t if t[0] != "e" else ["e", "00" * 32] for t in events[1]["tags"]])
        self.assertProblem(self.problems(wrong), "no e tag naming the asset")
        self.assertEqual(run("verify", self.save(without))[0], 1)

    def test_cross_reference_failures(self):
        events = self.release()

        def mutate(index, name, value):
            changed = copy.deepcopy(events)
            tags = [[t[0], value] if t[0] == name else t for t in events[index]["tags"]]
            changed[index] = self.resign(events[index], tags=tags)
            return changed

        self.assertProblem(self.problems(mutate(2, "d", "com.other.app")), "release i")
        self.assertProblem(self.problems(mutate(0, "i", "com.other.app")), "asset i")
        self.assertProblem(self.problems(mutate(1, "d", "com.example.app@9")), "'<i>@<version>'")
        self.assertProblem(self.problems(mutate(0, "version", "9.9")), "asset version")

    def test_missing_events_and_asset_rules(self):
        events = self.release()
        self.assertProblem(self.problems(events[:2]), "exactly one app event")
        self.assertProblem(self.problems(events + [events[0]]), "found 2")
        self.assertProblem(self.problems({"not": "a list"}), "JSON array")
        noisy = list(events)
        noisy[0] = self.resign(events[0], content="hello")
        self.assertProblem(self.problems(noisy), "content must be empty")
        noisy[0] = self.resign(events[0], tags=events[0]["tags"] + [["d", "x"]])
        self.assertProblem(self.problems(noisy), "'d' tag")

    def test_unreadable_verify_input(self):
        code, _, err = run("verify", str(self.tmp / "missing.json"))
        self.assertEqual(code, 1)
        self.assertIn("cannot read", err)

    def save(self, events):
        path = str(self.tmp / "tampered.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(events, f)
        return path


if __name__ == "__main__":
    unittest.main()
