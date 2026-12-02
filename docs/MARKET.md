# revive-market: signed releases on Nostr

First step of the decentralized App Market (docs/VISION.md, "A market without a center"). A developer
describes an app release as signed Nostr events that anyone can verify. The events use the format
Zapstore already publishes (NIP-82, Software Applications), so Zapstore's Android apps and revive's
market speak one format. There is no server, no relay and no account: identity is a key.

Everything is Python 3 standard library only and runs on the phone and on a PC:

| File | What |
|---|---|
| `tools/market/nostr.py` | secp256k1, BIP-340 Schnorr sign/verify, NIP-01 event id/sign/verify, NIP-19 `npub`/`nsec` |
| `tools/market/revive-market` | the command line: `key`, `release`, `verify` |
| `tools/market/test_market.py` | tests: `python tools/market/test_market.py` (Linux and Windows, no network) |
| `tools/market/bip340-test-vectors.csv` | the official BIP-340 vectors (bitcoin/bips, `bip-0340/test-vectors.csv`) |

## Commands

```
revive-market key new [--force]
revive-market key show
revive-market release APK --url URL [--channel main] [--summary TEXT] [--name NAME]
                      [--license SPDX] [--repository URL] [-o FILE]
revive-market verify FILE.json [--apk APK]
```

**Keys.** `key new` creates a random secret key in `$XDG_CONFIG_HOME/revive-market/key` (default
`~/.config/revive-market/key`), as 64 hex characters, mode 0600 on POSIX (the directory 0700). It prints the
`npub` and refuses to overwrite an existing key unless `--force` is given (the old key is then lost for good:
back it up first). The secret key is never printed. `key show` prints the `npub` and the hex public key.

**Release.** `release` reads `versionName`, `versionCode`, the package name, `minSdkVersion` and the label from
the APK's binary manifest (with `tools/revive-port/revive-port.py`, the same parser `revive-android` uses:
`/usr/lib/revive/revive_port.py`, else the copy in the checkout), computes the file's sha256 and size and writes
a JSON array of three events signed with your key: asset, release, app. Without `-o` the array goes to stdout.
`--url` is where the APK can be downloaded (any mirror; the hash is what counts).

**Verify.** `verify` checks every event's id (recomputed from the content) and signature, that there is exactly one
asset, release and app event, that all three share one pubkey, the tags below, and the cross-references. With
`--apk` it also checks that the file's sha256 and size equal the asset's `x` and `size`. It exits 0 only when
everything holds; otherwise it prints one `FAIL:` line per problem on stderr and exits 1:

- an id that does not match the content (tampered content, tag, kind, time or pubkey)
- a signature that is not valid for the id and pubkey (including swapped signatures)
- events signed by different keys, a missing or duplicated event
- a missing required tag, an asset with a `d` tag or non-empty content, an `x` that is not a lowercase sha256 hex
- release `i` != app `d`, release `i` != asset `i`, release `d` != `<i>@<version>`, asset `version` != release
  `version`, no release `e` tag naming the asset id
- with `--apk`: sha256 or size differ from the asset's `x` / `size`

## The events

All three carry the same `created_at`. Tag names are the ones Zapstore's relay parses (read from
github.com/zapstore/relay, `pkg/events`: `app.go`, `app_release.go`, `app_asset.go`).

**Asset, kind 3063** (a regular event: no `d` tag, empty content; Zapstore's parser rejects an asset with content)

| Tag | Value |
|---|---|
| `i` | app id: the APK package name |
| `x` | sha256 of the APK, lowercase hex |
| `version` | `versionName` |
| `f` | `android-arm64-v8a` (ATL runs arm64 and Java-only APKs on revive) |
| `url` | the download URL given with `--url` |
| `m` | `application/vnd.android.package-archive` |
| `size` | file size in bytes |
| `version_code` | `versionCode` |
| `filename` | the APK's file name |
| `min_platform_version` | `minSdkVersion`, only when the manifest has one |

**Release, kind 30063** (addressable; content empty)

| Tag | Value |
|---|---|
| `d` | `<i>@<version>` |
| `i` | app id, equal to the app's `d` |
| `version` | `versionName` |
| `c` | channel, default `main` |
| `e` | the asset event's id (repeatable; one asset here) |

**App, kind 32267** (addressable; content empty)

| Tag | Value |
|---|---|
| `d` | app id (the package name) |
| `name` | `--name`, else the manifest label when it is a plain string, else the package name |
| `f` | `android-arm64-v8a` |
| `summary`, `license`, `repository` | only when `--summary`, `--license`, `--repository` are given |

Events are NIP-01: `id` is the sha256 of `[0,pubkey,created_at,kind,tags,content]` as compact JSON with
`ensure_ascii=False`; `sig` is a BIP-340 signature of the id with fresh random `aux_rand` (`os.urandom`).

## Zapstore compatibility

The kinds (3063, 30063, 32267), the required tags and the `<i>@<version>` release `d` follow Zapstore's relay
rules, so these events should be accepted by it and shown by Zapstore clients. Not yet tried against a real
Zapstore relay: nothing in this step talks to the network. Optional Zapstore tags that are not written:
`icon`, `image`, `t`, `url` on the app; `supported_nip`, `variant`, `commit`, `min_allowed_version`,
`min_allowed_version_code`, `target_platform_version`, `executable` on the asset.

**`apk_certificate_hash` is not written yet.** It is optional, and filling it needs the APK signing block
(v2/v3) parsed to get the signer certificate; that is a later step. Until then `verify` cannot tie a release to
the APK's own signing certificate: trust rests on the Nostr key and the file hash.

## Security notes

- `nostr.py` carries a `ponytail:` comment: the pure-Python signer is not constant-time. That is acceptable for
  a command line tool signing on the user's own device; the upgrade path is libsecp256k1 through `ctypes`.
- The signature check in `verify` proves the events were signed by the holder of the pubkey and not changed. It
  does not say that the pubkey is the real developer: that is what the web of trust below is for.

## Not built yet

- Publishing events to relays and fetching them back (no relay code at all).
- Ratings and a web of trust (whose rating counts for whom), reproducible-build attestations.
- The market UI in the shell, install flow from a release, update checks.
- Lightning payments to developers.
- `apk_certificate_hash` and the other optional tags above; non-APK assets (Debian packages, PWAs).
- Key backup and import tooling (a key file can be copied by hand; `nsec1...` is accepted in the key file).
