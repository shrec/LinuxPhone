# revive-market: signed releases on Nostr

First steps of the decentralized App Market (docs/VISION.md, "A market without a center"). A developer
describes an app release as signed Nostr events that anyone can verify, and moves them over Nostr relays. The
events use the format Zapstore already publishes (NIP-82, Software Applications), so Zapstore's Android apps and
revive's market speak one format. There is no server of our own and no account: identity is a key, storage is
whatever public relays you choose.

Everything is Python 3 standard library only and runs on the phone and on a PC:

| File | What |
|---|---|
| `tools/market/nostr.py` | secp256k1, BIP-340 Schnorr sign/verify, NIP-01 event id/sign/verify, NIP-19 `npub`/`nsec` |
| `tools/market/relay.py` | relay client: WebSocket (RFC 6455, `ws://` and `wss://`) and NIP-01 publish/query |
| `tools/market/wot.py` | reviews (NIP-22 comments with a rating tag), NIP-02 follow lists and the web-of-trust score: pure functions |
| `tools/market/revive-market` | the command line: `key`, `release`, `verify`, `publish`, `fetch`, `search`, `trust`, `review`, `reviews`, `install`; `--json` on `search`, `fetch`, `reviews`, `trust list`, `key show` |
| `tools/market/test_market.py` | tests: `python tools/market/test_market.py` (Linux and Windows, no network) |
| `tools/market/test_relay.py` | relay tests against an in-process fake relay: `python tools/market/test_relay.py` (no network) |
| `tools/market/test_wot.py` | wot.py, trust list and review -> reviews tests, using that fake relay: `python tools/market/test_wot.py` (no network) |
| `tools/market/test_search.py` | `search` and every `--json` output, using that fake relay: `python tools/market/test_search.py` (Linux and Windows, no network) |
| `tools/market/test_install.py` | `install` against that fake relay, a local http server and a `revive-android` stub; build.sh's install commands: `python tools/market/test_install.py` (no network) |
| `tools/market/bip340-test-vectors.csv` | the official BIP-340 vectors (bitcoin/bips, `bip-0340/test-vectors.csv`) |
| `market/` | the phone UI, `revive-market-app` (Qt 6 Quick) over this command line, and its test: see "Market app" |

## Commands

```
revive-market [--proxy socks5h://HOST:PORT | --tor] COMMAND ...   (publish, fetch, search, review, reviews, install)
revive-market key new [--force]
revive-market key show [--json]
revive-market release APK --url URL [--channel main] [--summary TEXT] [--name NAME]
                      [--license SPDX] [--repository URL] [-o FILE]
revive-market verify FILE.json [--apk APK]
revive-market publish FILE.json [--relay URL ...] [--timeout SECONDS]
revive-market fetch APP_ID [--relay URL ...] [--author NPUB_OR_HEX] [-o FILE.json] [--timeout SECONDS] [--json]
revive-market search [TEXT] [--relay URL ...] [--platform PLATFORM|any] [--limit N] [--all] [--timeout SECONDS] [--json]
revive-market trust add|remove NPUB_OR_HEX
revive-market trust list [--json]
revive-market review APP_ID --author NPUB --rating 1-5 [--text TEXT] [--relay URL ...] [--timeout SECONDS]
revive-market reviews APP_ID --author NPUB [--relay URL ...] [--depth 1|2] [--timeout SECONDS] [--json]
revive-market install APP_ID [--author NPUB_OR_HEX] [--relay URL ...] [--grant GROUP[,GROUP]] [--sdk-int N]
                      [--keep APK_PATH] [--timeout SECONDS]
```

`trust`, `review` and `reviews` are described under "Reviews and trust" below, `install` under "Install", `search`
under "Search" and the `--json` output (the contract for a graphical market app) under "JSON output".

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

## Publish and fetch

`publish FILE.json` runs the same checks as `verify` first and refuses a file that fails them (nothing is sent).
Then it sends every event to every relay in the relay list and prints one line per relay and event:

```
wss://relay.example  asset   3f2a9c1d04b7  accepted
wss://relay.example  release 9b01e2c7a5d3  rejected: blocked: not on the allow list
wss://other.example  app     c44d90b1e7aa  unreachable: cannot connect: [Errno 111] Connection refused
```

It exits 0 only when at least one relay accepted all the events, so a file that reached one relay completely
counts as published; a relay that took two of three does not count. `--timeout SECONDS` (default 10) limits each
connect, handshake and answer.

`fetch APP_ID` asks the relays for the app event (kind 32267, `#d` = APP_ID) and the release events (kind 30063,
`#i` = APP_ID), both limited, keeps the newest release per author (`created_at`), asks for the assets named by
that release's `e` tags (kind 3063, by id and author) and writes the `[asset, release, app]` array to stdout or
`-o FILE.json`, in the order and shape `release` writes it. The result is run through the `verify` checks before
anything is written, so `verify FILE.json` accepts it; `verify --apk` then ties it to the downloaded APK.

- Without `--author`, fetch lists the authors that published the app (npub, app name, newest version). If there is
  exactly one it fetches that release; with several it prints the list and exits 1: **it never picks an author
  for you.** Run it again with `--author npub1...` (or 64 hex characters) to choose. With `--author` the relays
  are asked for that author's events only.
- Every event a relay sends is checked (id and signature, `nostr.check_event`) and must match the filter that
  was asked for. Other events are dropped and counted ("dropped N invalid events" on stderr). A relay can hold
  something back, but it cannot make you accept a forged or altered event.
- A relay that is unreachable, times out, or ends with NOTICE or CLOSED is reported on stderr and the others
  are still used; fetch fails only when no relay could be reached or when the result does not verify.

### The relay list

Precedence, first match wins, and **only the relays in that list are contacted**:

1. `--relay URL` (repeatable) on the command line
2. `$XDG_CONFIG_HOME/revive-market/relays` (default `~/.config/revive-market/relays`): one URL per line, `#`
   starts a comment, blank lines are ignored; a file with no URL is an error, not a reason to use the defaults
3. the built-in defaults: `wss://relay.zapstore.dev`, `wss://relay.damus.io`, `wss://nos.lol`

URLs are `wss://` (the certificate chain and host name are always verified with `ssl.create_default_context()`;
there is no option to turn that off) or `ws://` (unencrypted: a warning is printed unless it is `localhost`).

### What the relays learn

Every relay you contact sees your **IP address** and the **app ids you ask for** (and for `publish`, the signed
events, which are public by design). With a few relays in the list, each of them learns that. `--tor` (or another
SOCKS5 proxy) takes the first away; it cannot take the second, see below.

### Tor and proxies

```
revive-market --tor install APP_ID
revive-market --proxy socks5h://127.0.0.1:9050 search TEXT
```

`--proxy URL` and `--tor` are global options (also accepted after the command) for the commands that connect:
`publish`, `fetch`, `search`, `review`, `reviews` and `install`. `--tor` means `--proxy socks5h://127.0.0.1:9050`,
the port the Debian `tor` package listens on (the optional `tor` build bundle, `APPS="... tor"`, installs it; its
systemd service starts at boot). Without either option the proxy is the one URL in
`$XDG_CONFIG_HOME/revive-market/proxy` (default `~/.config/revive-market/proxy`; `#` starts a comment, blank lines
are ignored), and without that file connections are direct, as before. Precedence: `--proxy` or `--tor`, then the
file; `--proxy` and `--tor` together are an error. A broken file is an error for the commands that connect, not a
reason to connect directly (delete it to go back to direct connections); `key`, `verify`, `release` and `trust` never
read it.

- **What is routed.** Every relay connection (WebSocket, `ws://` and `wss://`) and, in `install`, the download of
  the APK with its redirects. `install` is the only command with a second host (the asset's `url`); it goes through
  the same tunnel.
- **How.** A SOCKS5 CONNECT with the host name sent as a domain name (address type 3): the proxy resolves it, so
  no DNS query leaves this machine and none is made by it. TLS (`wss://`, `https://`) is then run end to end to
  that host name, with the certificate chain and host name verified as always.
- **Only `socks5h://host:port`** is accepted (port 1080 if left out; no user name or password: only the "no
  authentication" method is spoken). `socks5://` (the client resolves the name itself, which would leak it) and
  `http://` proxies are refused with an error before anything is contacted.
- **No silent fallback.** If the proxy cannot be reached (or is not SOCKS5, or wants authentication) the command
  fails with an error and nothing is sent in the clear to the relay or the download host. A proxy that refuses one
  relay (host unreachable, ...) only leaves that relay out, as an unreachable relay always did.
- **Which path is used** with a proxy is said once on stderr, before the first connection: `revive-market:
  connecting via socks5h://127.0.0.1:9050 (the proxy resolves host names)`. A direct connection (no proxy
  configured) prints nothing, exactly as before. Messages are on stderr, so `--json` output stays one document.

What it hides: your **IP address** from the relays and from the download host (they see the Tor exit, not you), and
the lookup of their names from your network. What it does not hide: the **app ids you ask for** are still in the
`REQ` filters the relays receive (and the app id and author in `install`), so a relay can still log what was
asked, and what you publish or review is public and signed with your key whatever the route. Traffic to a Tor
entry guard is visible to your network (that you use Tor, not what for). Timing and the size of the APK can still
single out a download. With more than one relay in the list, they all see the same Tor exit unless Tor builds
separate circuits for them: do not take `--tor` as unlinkability between your requests. The tests run against a
fake SOCKS5 server, not against a real Tor.

### Trust

The signature proves that the holder of a key published the release and that nobody changed it, and `verify
--apk` proves the APK is the one the release describes. It does not prove that the key belongs to the developer
you have in mind: that stays the user's decision (hence `--author`). Signed reviews weighed by a personal web of
trust help with that choice: see "Reviews and trust" below.

### relay.py

`tools/market/relay.py` is the client under `publish` and `fetch`, standard library only: a WebSocket client
(RFC 6455) over `socket` and `ssl` (upgrade handshake with a random `Sec-WebSocket-Key` and a check of
`Sec-WebSocket-Accept`, masked client frames, 7/16/64-bit lengths, continuation frames, ping answered with pong,
close handshake, a deadline per operation, frames over 4 MiB refused) and the NIP-01 client messages: `EVENT`
waiting for `OK`, and `REQ` collecting `EVENT` until `EOSE` (or `CLOSED`, `NOTICE`, the time limit) and then
`CLOSE`. `WebSocket` and `Relay` take an optional `proxy="socks5h://host:port"`: the SOCKS5 client (RFC 1928,
"no authentication" method only, command CONNECT) sends the relay's host name as a domain name (address type 3),
so the proxy does the DNS lookup and this machine never does, and `wss://` then runs TLS to that host name over
the tunnel with `ssl.create_default_context()`. `parse_proxy` refuses every other URL; `ProxyError` (a
`RelayError`) is a proxy that cannot be used. Without a proxy the code path is the one it always was.

## Install

```
revive-market install APP_ID [--author NPUB_OR_HEX] [--relay URL ...] [--grant GROUP[,GROUP]] [--sdk-int N]
                      [--keep APK_PATH] [--timeout SECONDS]
```

`install` is the whole way from a market entry to an app in the sandbox ([ANDROID-APPS.md](ANDROID-APPS.md)):

1. **Fetch**, exactly as `fetch` does and with the same author rule: with several authors and no `--author` it
   lists them and stops, before anything is downloaded. The events are checked with the `verify` rules.
2. **Trust line.** It prints `trust: APP_ID by NPUB: ...` with the score line `reviews` computes for that
   author and app (depth 2, your trust list and key). No reviews, no roots or no reachable relay only change
   the text of that line: it is information, not a gate, and the choice stays yours.
3. **Download** the asset's `url` (`http://` or `https://`; `https://` verifies the certificate chain and host
   name) with `urllib`, streaming into a temporary file `.revive-market-*.apk` in the folder of the final
   location (the folder of `--keep`, else the system temporary folder). It reads at most the asset's `size` tag
   (never more than 512 MB; also 512 MB when there is no size tag): a server that announces more in
   `Content-Length`, or sends more than that, is dropped at once and nothing more is read. Redirects are followed
   only to `http`/`https` and never from `https` down to `http`.
4. **Verify** the file with the `verify --apk` code: its sha256 must equal the asset's `x` and its size the
   asset's `size` (an asset without a `size` tag therefore fails here). On any mismatch the temporary file is
   deleted, the `FAIL:` lines are printed and nothing is installed (exit 1).
5. **Install** only a verified APK with `revive-android install APK`, passing `--grant` (as often as given) and
   `--sdk-int` through, and exits with its status. `revive-android` is the one on `PATH`, else
   `tools/atl/revive-android` next to this checkout; if neither exists the command fails before it contacts
   anything. The temporary APK is deleted afterwards. `--keep APK_PATH` instead moves the verified APK to that
   path and keeps it, also when the installation fails.

Only the relays in the relay list and the asset's own `url` (and what it redirects to) are contacted. The download
ignores the proxy variables of the environment (`http_proxy`, `https_proxy`, ...): without `--proxy`, `--tor` or a
proxy file it connects to the host in the `url` directly. With one of them (see "Tor and proxies") the download,
the redirects included, goes through the same SOCKS5 tunnel as the relay connections, and the host name of the
`url` is resolved by the proxy, not here. The download host learns your IP address (the proxy's exit address with
Tor) and which file you asked for, as any web server would. The signature, the hash
and the size say that the file is the one the author published; they do not say that the author is who you think
it is (see "Trust").

On the phone the `android` build bundle installs `revive-market` (a small launcher) and its modules
(`revive_market.py`, the program itself, `nostr.py`, `relay.py`, `wot.py`) in `/usr/lib/revive/market/` with a
symlink `/usr/bin/revive-market` (the launcher resolves its real path, imports `revive_market.py` from there, which
finds the other modules next to it, and `revive-port` at `/usr/lib/revive/revive_port.py`). `tools/market/test_install.py` runs the command end
to end against the fake relay, a local http server and a stub for `revive-android`, and runs build.sh's install
commands into a temporary root (Linux only).

## Updates

```
revive-market updates [--relay URL ...] [--timeout SECONDS] [--json]
revive-market upgrade APP_ID | --all [--relay URL ...] [--sdk-int N] [--timeout SECONDS]
```

**What is recorded.** After a successful `install` (`revive-android install` exited 0) the app is written to
`$XDG_DATA_HOME/revive-market/installed.json` (default `~/.local/share/revive-market/installed.json`), a JSON
object keyed by the Android package. Each record holds `app_id`, `author` (the hex key), `version`,
`version_code`, `sha256` (of the APK), `certificates` (the sha256 of the signing certificates found in the APK
itself, the same reader `install` uses, not what the asset claims), `sdk_int` (`null` unless `--sdk-int` was
given) and `installed_at` (UTC). Nothing about the relays is stored. The file is replaced atomically (a
temporary file in the same folder, flushed, then renamed), so a crash leaves the old file or the new one. A file
that cannot be read is never overwritten: `install` then says on stderr that the app was not recorded, and
`updates` fails. Installing a package again replaces its record. A failed install records nothing.

**The rule.** An update must come from the **same author key** and carry the **same APK signing certificate** as
the installed version. Both are needed: the author key says who published the release, the certificate is what
Android itself ties an app to. Without the second one a relay (or whoever holds it) could not forge an author, but
a new key, or a stolen one, could still replace an app; without the first any signed APK would do. An update from
another author, signed with another certificate (or with none that can be read, or with none recorded), or with a
`version_code` that is not newer, is refused, and nothing is installed. To replace an app on purpose, remove it
(`revive-android remove`) and `install` the new one: that is a choice you make, not something an update does.

**`updates`** asks the relays for the newest release of each recorded app by the *recorded author* (the same
fetch and checks as `install`) and lists the apps whose `version_code` is higher than the recorded one. A release
by another author is never looked at; an app that is not newer is not listed. A relay that cannot answer, or
a release that does not pass `verify` or has no `version_code`, is reported on stderr
(`PACKAGE: cannot check for an update: ...`) and the app is skipped; it is never shown as "no update", and the
exit status is 1 when any app could not be checked. Text output is one line per update and a summary.

With `--json`, stdout is exactly one document and every message goes to stderr:

```
{"updates": [{"package": "com.example.app", "app_id": "com.example.app", "author": "<hex>",
              "installed_version": "1.0", "installed_version_code": 1,
              "available_version": "2.0", "available_version_code": 2}],
 "checked": 1,
 "failed": [{"package": "com.example.other", "app_id": "com.example.other", "error": "..."}]}
```

`checked` is the number of apps whose newest release was read, `failed` the ones that could not be checked
(empty when all could).

**`upgrade APP_ID`** (the package or the app id) or **`upgrade --all`** runs the install path for the newer
release: download, sha256 and size check, certificate check against the asset, and then the rule above against
the recorded author and certificates, before `revive-android install` runs. The grants are kept: the groups on
the `Granted:` line of `revive-android permissions PACKAGE` (that is revive-android's text format; one function
parses it) are passed as `--grant`, and the `--sdk-int` recorded at install is reused unless `--sdk-int` is given.
On success `installed.json` is updated; on failure (a refusal, a failed `revive-android`) it keeps the old record.
An app that is already current prints `up to date`. With `--all` a refusal for one app is reported on stderr and
the others go on; the exit status is 1 if any failed. `updates` and `upgrade` accept `--proxy`/`--tor` like
`install` (see "Tor and proxies"). `tools/market/test_update.py` covers it against the fake relay, a local http
server and a stub `revive-android`.

## Reviews and trust

Trust is personal (docs/VISION.md): a rating counts by who gave it, first the keys the user trusts, then the keys
those follow, instead of one global score that fake accounts can buy. Implemented in `tools/market/wot.py`
(pure functions: no network, no files) and the `trust`, `review` and `reviews` commands.

```
revive-market trust add|remove NPUB_OR_HEX
revive-market trust list
revive-market review APP_ID --author NPUB --rating 1-5 [--text TEXT] [--relay URL ...] [--timeout SECONDS]
revive-market reviews APP_ID --author NPUB [--relay URL ...] [--depth 1|2] [--timeout SECONDS]
```

### The review format

A review is a NIP-22 comment, **kind 1111**, on the app event (kind 32267) of the app's author. Content is the
review text (it may be empty). Tags:

| Tag | Value |
|---|---|
| `A` | `32267:<app author pubkey hex>:<app id>`, the root: the app event's coordinate |
| `K` | `32267` |
| `a` | the same coordinate (the parent is the app event too) |
| `k` | `32267` |
| `P` | the app author's pubkey, hex |
| `rating` | one integer from `1` to `5`, as text |

**The `rating` tag is revive's own convention. It is not a NIP.** Other NIP-22 clients ignore it and show the
review as an ordinary comment with its text, so a review stays readable everywhere. A review is a regular event
signed with the reviewer's key, so `relay.py` checks id and signature before wot.py sees it.

`wot.py` accepts an event as a review only when it is kind 1111, has exactly one `rating` tag whose value is one
of `1`, `2`, `3`, `4`, `5` (the exact text: `0`, `6`, ` 3`, `+3`, `3.0` are not ratings) and exactly one `A` tag
equal to the coordinate of the app asked about. Anything else is ignored, and a malformed newer event does not
replace an older valid review. Only the newest review of each reviewer key counts for an app (`created_at`; on a
tie the lowest id wins, as in NIP-01), so changing your mind is publishing a new review.

### The trust list

`$XDG_CONFIG_HOME/revive-market/trust` (default `~/.config/revive-market/trust`): one key per line, hex (an `npub1...`
is accepted too), `#` starts a comment, blank lines are ignored; a line that is not a key is reported and
skipped. `trust add` and `trust remove` take an `npub1...` or 64 hex characters and change only the lines that
hold that key (comments stay); `trust list` prints the keys as npub and hex. The **roots** of the web of trust are
the keys in this file plus the user's own key, if one exists (`key new`). Nothing is trusted by default and no
list is shipped: the user decides.

### The score

`reviews` asks the relays for kind 1111 with `#A` = the coordinate (every event is signature-checked by
`relay.py`). With `--depth 2` (the default) it also fetches the roots' NIP-02 follow lists (kind 3, the newest of
each root; `p` tags with 64-hex keys) and asks, by name, for the reviews of the roots and of the keys they follow,
so strangers' reviews cannot crowd the ones that count out of a relay's answer. Each review lands in one group:

| Group | Who | Weight |
|---|---|---|
| trusted | a root | 1 |
| second | a key a root follows that is not itself a root (follows are not followed further) | 0.5 |
| others | everyone else | counted and listed in the breakdown, **never part of the score** |

The score is the weighted mean of trusted and second, `(sum of rating * weight) / (sum of weights)`, from 1 to 5, or
**none** when there are no such reviews. `--depth 1` uses the roots only. The app author's own review never counts,
whatever else they are (even a root, even followed by one): it is reported on its own line.

`reviews` prints the score, the count and mean of each group, and each trusted and second-degree review as npub,
rating and the first line of its text. With no roots it says `you have no roots yet` and that the score is
unavailable: add keys with `trust add`. Example:

```
reviews of com.example.app by npub1... (3 relay(s) asked, depth 2)
score: 4.00 / 5 (weighted mean of 3 reviews: 2 trusted, weight 1; 1 second-degree, weight 0.5)
trusted (weight 1): 2 reviews, mean 4.50
  npub1...  4  solid
  npub1...  5  great
second-degree (weight 0.5): 1 review, mean 2.00
  npub1...  2  meh
others (not counted): 5 reviews, mean 1.00
```

### Why there is no global rating

Anyone can create a Nostr key for free, so any average over all reviews is for sale: fifty new keys rating an app 1
(or 5) move a global mean as much as fifty real users. Here those keys land in "others", which never enters the
score, however many they are (a test publishes fifty and checks that the score does not change). A key counts only
when the user, or someone the user trusts, vouches for it by following it. The cost: with few roots the score is
often "none" for an app nobody you trust has reviewed, and it is only as good as the keys you chose. The
breakdown shows how many reviews were left out so that the user can see that, instead of a number that hides it.

Not built: hiding the app you ask about from the relays (Tor hides your IP address, see "Tor and proxies"),
Lightning. The phone UI is the "Market app" below. See "Not built yet" below.

## Search

```
revive-market search [TEXT] [--relay URL ...] [--platform PLATFORM] [--limit N] [--all] [--json] [--timeout SECONDS]
```

`search` is the catalog: it lists the apps the relays hold, so that a market UI (or a person) can browse before
`fetch` or `install`. It asks every relay in the relay list for app events (kind 32267) with a `REQ` filter
`{"kinds": [32267], "limit": N}` plus `"#f": [PLATFORM]` unless `--platform any` is given, and then:

1. keeps only the **newest app event per (author, `d`)** (`created_at`; on a tie the lowest id wins, as in
   NIP-01), so an author's older versions of the same app listing never show up;
2. keeps the apps whose app id (`d`), `name` or `summary` contains `TEXT`, ignoring case (no `TEXT`: everything);
3. leaves out the apps whose author published no release, unless `--all` is given (see "Apps without a release"
   below);
4. sorts the apps whose **author is one of your roots** first (the keys in the trust list plus your own key, the
   same roots `reviews` uses), then by name (case-insensitive, then app id), and prints one line per app.

`--platform` is the `f` tag asked for, default `android-arm64-v8a` (what revive runs); `--platform any` sends no
`#f` filter and also lists apps without one. `--limit N` (default 100) is the `limit` of the filter: the number
of app events asked of **each** relay. A name with no `name` tag is listed under its app id.

Human output, one line per app: name, app id, the author's `npub` cut to 16 characters plus `...`, and the first
line of the summary, all separated by two spaces and cut to the terminal width (`$COLUMNS`, else the terminal's own width, else 80; control
characters in names and summaries are shown as `?`). Messages (a relay that is unreachable, "no app found") go to
stderr; an empty catalog is not an error (exit 0).

```
Atlas  org.maps.viewer  npub1qqqqqqqqqqq...  Offline maps and routes
Pigeon  com.chat.app  npub1wwwwwwwwwww...  Talk to your friends
```

**NIP-50 search.** With a non-empty `TEXT`, every relay is also asked a second, separate `REQ` with the filter
`{"kinds": [32267], "search": TEXT, "limit": N}` (plus `"#f"` when a platform is set), so that a relay which
implements NIP-50 can look beyond its newest `--limit` app events. It is a separate query because a relay without
NIP-50 answers it with `CLOSED` (measured: `relay.damus.io` and `nos.lol` do; `relay.zapstore.dev` returns
matches): that answer is ignored without a message, and the events of the plain query are kept. The events of both
queries are merged (no duplicates) and then filtered locally exactly as above, so a relay that ignores `search` and
returns unrelated apps changes nothing. No `search` filter is sent when `TEXT` is empty.

**Apps without a release.** After the list is known, the relays are asked for the release events
`{"kinds": [30063], "authors": [the listed authors], "#i": [the listed app ids]}` (in chunks of 10 apps per
filter; the filters are sent together, at most 5 filters in one REQ (more made `relay.zapstore.dev` time out), so
233 apps are 24 filters in 5 REQs per relay rather than 24 round trips) and each app gets `has_release`: true when
a release event of **its own author** carries an `i` tag equal to its app id (another author's release of the same
app id does not count). An (author, app) without a release cannot be installed (`install` and the Market app's app
page fail with "published no release"), so `search` leaves those apps out of the human output and of `--json`;
`--all` keeps them. An app is `false` only when **every** relay asked answered the REQ that carried it (EOSE),
none cut it short, and no release was seen: a relay that failed, timed out or was closed may be the one that
holds the release (the others often hold almost none), so `has_release` is `null` ("unknown", shown, never
hidden) when not every relay answered, e.g. when `relay.zapstore.dev` drops the connection but `relay.damus.io`
and `nos.lol` answer. The same holds for an answer that may be cut short: every version of an app is its own
release event and relays cap the events of one REQ, so each chunk is judged on its own: when a relay ended the
REQ that carried the chunk with the event limit, or 200 or more release events that match the chunk (its authors
and app ids) came back, the apps of that chunk that were not seen get `null`, not `false` (a heuristic for
unknown relay caps). With `--json` and `--all`, `has_release` tells the kinds apart. When apps were hidden, a
line on stderr says how many; "no app found" is printed only when no app matched at all, not when every match
was hidden.

**What search can and cannot see.** Nostr has no global index and no server of our own: `search` sees only what
the relays you ask hold, and a relay decides what it returns (its own `limit` ceiling, what it keeps, what it
filters out). Another relay may know apps this one never saw. The text match is done here, after the relays
answered, on the newest `--limit` app events of each relay plus whatever NIP-50 search returned: on a relay
without NIP-50 and with a small `--limit`, an app that matches `TEXT` but is older than those events is not found.
Raise `--limit`, or add relays with `--relay`, to look further. Every event is signature-checked by
`relay.py` like everywhere else, but listing an app says nothing about its author: see "Trust", and the first
sort key only says that you trust the author's key, not that the app is good.

## JSON output

`--json` is accepted by `search`, `fetch`, `reviews`, `trust list` and `key show`. These shapes are the contract
the market UI reads. With `--json`:

- **stdout holds exactly one JSON document** (followed by a newline) and nothing else; it is ASCII only
  (non-ASCII characters are `\uXXXX` escapes), so a console or pipe with a legacy encoding cannot damage it.
- **Every human message goes to stderr**: relay warnings, "wrote N events", the lines `reviews` and `fetch` print,
  the list of authors when `fetch` needs `--author`. The exit status is the same as without `--json`.
- **When the command fails (exit 1) stdout is empty**, there is no error document: the reason is on stderr.
- Keys are fixed; a value that does not exist is `null`, never a missing key. Hex keys are lowercase, `npub` is
  NIP-19, `created_at` is a Unix time in seconds (an integer).
- Text written by others (`name`, `summary`, review `text`) is passed on **as it is**, with newlines and control
  characters: a UI shows it as plain text and decides how much of it to show. (The human output shortens it and
  replaces control characters.)

### search

```
{
  "relays": 2,
  "apps": [
    {
      "app_id": "org.maps.viewer",
      "name": "Atlas",
      "summary": "Offline maps and routes",
      "npub": "npub1...",
      "pubkey": "<64 hex>",
      "trusted": true,
      "platforms": ["android-arm64-v8a"],
      "license": "MIT",
      "repository": null,
      "created_at": 1700000000,
      "has_release": true
    }
  ]
}
```

`relays` is the number of relays that answered (the unreachable ones are not counted). `apps` is in the order
described above (trusted authors first, then by name) and is `[]` when nothing matches. Per app: `app_id` is the
event's `d`; `name` the `name` tag, else the app id; `summary` the `summary` tag, `""` when there is none;
`pubkey` and `npub` the author; `trusted` is true when the author is one of your roots; `platforms` all the `f`
tags of the event; `license` and `repository` the tags of that name or `null`; `created_at` the event's time;
`has_release` is `true` when a release event (kind 30063) of that author carries an `i` tag equal to the app id,
`false` when **every** relay asked answered the release query (ended with EOSE) and none had one (these apps are
only listed with `--all`), and `null` when nobody can tell, so the app is kept and never hidden: **not every relay
answered** the release query (one failed, timed out or was closed), or the answer may have been cut short (see
"Apps without a release") and this app was not in it.
Two authors of the same `app_id` are two entries (`fetch --author` picks one).

### fetch

The array of three signed events that `fetch` writes with `-o`, in the order `release` writes it: asset, release,
app. With `--json` the array is on stdout **also when `-o FILE` is given** (the file gets the same events, with
non-ASCII characters unescaped). Each event is a NIP-01 event:
`{"id", "pubkey", "created_at", "kind", "tags", "content", "sig"}`. With several authors and no `--author` there
is no document: the authors are listed on stderr and the exit status is 1.

### reviews

```
{
  "score": 4.0,
  "trusted": {"count": 1, "mean": 4.0, "reviews": [
    {"npub": "npub1...", "rating": 4, "text": "solid", "created_at": 1700000000}
  ]},
  "second": {"count": 0, "mean": null, "reviews": []},
  "others": {"count": 0, "mean": null, "reviews": []},
  "author": {"count": 0, "mean": null, "reviews": []}
}
```

`score` is the web-of-trust score (a number from 1 to 5, `null` when no trusted or second-degree review exists or
you have no roots), as in "The score". The four groups are the ones of that section: `trusted`, `second`,
`others` (listed, never counted) and `author` (the app author's own review, never counted). Each group has
`count`, `mean` (`null` without reviews) and `reviews`, the newest review of each reviewer, newest first, with the
reviewer's `npub`, the `rating` (1 to 5, an integer), the full review `text` and `created_at`. Unlike the human
output, all four groups list their reviews. The header line and the score line that the human output prints go
to stderr.

### trust list

```
{"keys": [{"npub": "npub1...", "hex": "<64 hex>"}], "own": {"npub": "npub1...", "hex": "<64 hex>"}}
```

`keys` is the trust list in file order, without duplicates (`[]` when empty). `own` is your own key, which is
always a root and is not in `keys`, or `null` when you have no key yet.

### key show

```
{"npub": "npub1...", "hex": "<64 hex>"}
```

Only the public key: **the secret key is never part of any output**, `--json` or not.

## Market app

`market/` is the phone UI of the market: a Qt 6 Quick app, `revive-market-app` (launcher entry "Market",
`tools/market/revive-market.desktop`), installed with the `android` bundle because the market only works
together with `revive-android`. It is a front end over the command line and nothing else: the C++ class
`MarketBackend` runs `revive-market ... --json` and `revive-android permissions` with `QProcess` and parses what
they print, so there is no network or Nostr code in the app and the logic stays in `tools/market`.

What it shows:

- **Search**: a search field and the list `revive-market search --json` returns; authors that are one of your
  roots are marked "trusted author".
- **App page**: name, the author's `npub` (shortened), version and size (`fetch --json`), and the personal trust
  score from `reviews --json` with its breakdown (trusted, second-degree, and how many reviews from everyone
  else were left out) and the reviews of the people you trust. Without a score it says "no score yet: nobody you
  trust has reviewed it". It never shows a global average (see "Why there is no global rating").
- **Install**: the Install button runs `revive-market install APP --author HEX` with no grants and shows the
  command's output line by line while it runs; the page says that the app runs in a sandbox.
- **Permissions**: **granted after the install**, not before. When the install has succeeded the app asks
  `revive-android permissions PACKAGE` and shows one switch per requested group (network, camera, microphone,
  files; `audio`, the old name of `microphone`, is read as the same group); each switch runs
  `revive-android permissions PACKAGE grant|revoke GROUP`. Location and contacts are not available in the
  sandbox and are only reported. Apps can always play sound; only `microphone` lets them record, and the
  page says so.

The install state (running, finished, its log, the permission lists) belongs to one app: the backend keeps the
app id and package (`installAppId`, `installPackage`) of the install and the app page shows the log and the
switches only when they are its own, so another app's install never appears on a page and never asks about the
wrong package. When an app page opens, the backend runs `revive-android permissions APP`: exit code 0 means the
app is installed (its package is its app id), and its permission switches show at once.

A failed command (non-zero exit, a program that is missing) or an answer that is not the documented JSON shows
as a readable error on the page, never as a crash. The backend's commands are properties (`command`,
`androidCommand`); their defaults are `revive-market` and `revive-android`, and the environment variables
`REVIVE_MARKET_COMMAND` and `REVIVE_ANDROID_COMMAND` replace them (a command line, arguments separated by
spaces, `"double quotes"` keep a space inside one). That is how the tests point the app at
`market/tests/fake-tool.py` (canned output in the shapes above): `tst_marketbackend` tests the backend and
`tst_marketqml` loads the real QML module offscreen (it fails on a QML type that is not registered, an unresolved
singleton or a binding error). `ctest` runs both on Linux and on Windows (MinGW), where a Python 3 is needed.
Parsing `revive-android`'s `Requests:` and `Granted:` lines is the one place that reads text instead of JSON, in
one function (`MarketBackend::parsePermissions`).

## Zapstore compatibility

The kinds (3063, 30063, 32267), the required tags and the `<i>@<version>` release `d` follow Zapstore's relay
rules, so these events should be accepted by it and shown by Zapstore clients. Not yet tried against a real
Zapstore relay: the tests use a fake relay on 127.0.0.1, no network. Optional Zapstore tags that are not written:
`icon`, `image`, `t`, `url` on the app; `supported_nip`, `variant`, `commit`, `min_allowed_version`,
`min_allowed_version_code`, `target_platform_version`, `executable` on the asset.

### The signing certificate (`apk_certificate_hash`)

Zapstore's asset event carries `apk_certificate_hash`: the SHA-256 (lowercase hex) of the APK's signing
certificate in DER form. revive-market writes and checks it:

- **`release`** reads the APK's signing certificates with `revive-port` (`apk_signing_certificates`, Python
  standard library only) and adds one `["apk_certificate_hash", <hash>]` tag to the asset per signer. An APK
  whose certificate cannot be read (unsigned, or malformed) gets no tag, and `release` says so on stderr.
- **`verify --apk`** and **`install`** (after the sha256 and size check) read the same hashes from the APK they
  were given. When the asset has `apk_certificate_hash` tags, every one of them must be among the APK's
  certificates; otherwise the check fails (`FAIL: APK signing certificate <the APK's> does not match asset
  apk_certificate_hash <the asset's>`) and `install` installs nothing. When the asset has no such tag, a
  `note:` line says that the certificate was not checked; that is information, not a failure (releases made by
  other tools, or before this check, have none). A tag that is not a lowercase sha256 hex is a `verify` problem
  with or without `--apk`.

How the certificate is read: the v3 signature scheme block (id `0xf05368c0`) of the APK Signing Block, else the
v2 block (`0x7109871a`): the block sits right before the ZIP central directory (found through the End of Central
Directory record, ZIP64 included), its two size fields and the `APK Sig Block 42` magic are checked, and the
first certificate of each signer is hashed. An APK with no signing block (or none with a v2/v3 scheme block) falls
back to the v1 signature: the first certificate of the PKCS#7 `SignedData` in `META-INF/*.RSA`, `*.DSA` or
`*.EC` (a minimal DER reader; the BER indefinite-length form is not read). Every length is checked against its
enclosing field and a file that does not add up gives no certificate; nothing is executed.

What it checks, and what it does not:

- It proves that the same key signed this APK as the one the release names, so every release of an app that
  carries the tag is tied to one signing key, which is what Android itself relies on for updates.
- It does **not** prove who the developer is. The hash is whatever the author of the release wrote; the Nostr
  key (`--author`, `trust add`) is still the user's decision.
- It does **not** verify the signature. The APK's signature over its contents is not checked, nor is the
  certificate's validity (dates, chain, revocation), and only the first certificate of a signer is hashed. The
  file's sha256 already ties the bytes to the release; the certificate hash adds the key on top of that.
- A release without the tag is not checked this way, and a changed key between two releases of an app is not
  reported by itself: compare the hashes of the releases.

## Security notes

- `nostr.py` carries a `ponytail:` comment: the pure-Python signer is not constant-time. That is acceptable for
  a command line tool signing on the user's own device; the upgrade path is libsecp256k1 through `ctypes`.
- The signature check in `verify` proves the events were signed by the holder of the pubkey and not changed. It
  does not say that the pubkey is the real developer: choosing the author (`--author`) and the keys you trust
  (`trust add`) is the user's decision, see "Reviews and trust" above.
- Review text is written by strangers. `reviews` prints only the first line of it, with control and format
  characters replaced by `?`, so a review cannot move the cursor or recolour the terminal.

## Not built yet

- Writing reviews and update checks in the Market app (it browses, shows the personal score, installs and sets
  permissions, see "Market app"); the command line has `review`, `search`, `install`, `updates`, `upgrade` and the
  `--json` output.
- A global index of apps: Nostr has none (see "Search"); no local cache of what the relays returned.
- Hiding which apps you ask for: `--tor` hides your IP address from the relays and the download host, not the app
  ids in your queries (see "Tor and proxies").
- Lightning payments to developers.
- Reproducible-build attestations. The author of an app is still the user's decision, made with `--author`.
- A web of trust beyond two steps, importing a follow list into the trust list, reviews of a single release (a
  review is of the app), replies to reviews, and a "report this app" flow.
- Relay discovery (NIP-65 relay lists), relay authentication (NIP-42), a local cache of fetched releases,
  Blossom/other mirrors for the APK itself (the `url` tag is whatever the developer wrote).
- Fetching and publishing one asset per release only; a release with several assets keeps the one for
  `android-arm64-v8a`.
- Reading the certificate of an APK whose only signature is a v1 PKCS#7 in the BER indefinite-length form (such an
  APK counts as having no readable certificate); the other optional tags above; non-APK assets (Debian
  packages, PWAs).
- Key backup and import tooling (a key file can be copied by hand; `nsec1...` is accepted in the key file).
- `install` has no resume of an interrupted download, no update check and no uninstall of its own (use
  `revive-android remove`).
