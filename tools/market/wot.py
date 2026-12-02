"""wot: reviews and a personal web of trust for revive-market. Pure functions, no network, no files.

A review is a NIP-22 comment (kind 1111) on the app event (kind 32267) with one extra tag, ["rating", "1".."5"].
The rating tag is revive's own convention, not a NIP. Trust is personal: a review counts by who wrote it.

    roots   the user's own keys: the trust list, plus the user's own key
    trusted reviews by a root                         weight 1
    second  reviews by a key a root follows (NIP-02)  weight 0.5
    others  everyone else: listed and counted, never part of the score

The score is the weighted mean of trusted and second, or None when there are none. The app author's own review
never counts toward the score; it is reported on its own. Signatures are not checked here: relay.py has already
run nostr.check_event on every event it hands over. Python 3 standard library only. See docs/MARKET.md.
"""

KIND_FOLLOWS, KIND_COMMENT, KIND_APP = 3, 1111, 32267
WEIGHT_TRUSTED, WEIGHT_SECOND = 1.0, 0.5
RATINGS = ("1", "2", "3", "4", "5")  # the only accepted rating strings, compared exactly
_HEX = frozenset("0123456789abcdef")


def is_hex_key(value):
    """True for 64 lowercase hex characters."""
    return isinstance(value, str) and len(value) == 64 and all(c in _HEX for c in value)


def normalize_key(value):
    """A 64-hex key in lowercase, or None when `value` is not one."""
    if not isinstance(value, str):
        return None
    value = value.lower()
    return value if is_hex_key(value) else None


def coordinate(author, app_id):
    """The address of an app event: '32267:<author hex>:<app id>'."""
    key = normalize_key(author)
    if key is None:
        raise ValueError("the app author must be 64 hex characters")
    if not isinstance(app_id, str) or not app_id:
        raise ValueError("the app id must be a non-empty string")
    return "%d:%s:%s" % (KIND_APP, key, app_id)


def review_tags(author, app_id, rating):
    """The tags of a review of `app_id` by `author`: NIP-22 root and parent point at the app event, plus the
    rating tag (revive's convention)."""
    if isinstance(rating, bool) or not isinstance(rating, int) or not 1 <= rating <= 5:
        raise ValueError("the rating must be an integer from 1 to 5")
    where = coordinate(author, app_id)
    return [["A", where], ["K", str(KIND_APP)], ["a", where], ["k", str(KIND_APP)],
            ["P", normalize_key(author)], ["rating", str(rating)]]


def _tags(event, name):
    """The well-formed tags (lists of strings, at least a name) called `name`."""
    tags = event.get("tags")
    if not isinstance(tags, list):
        return []
    return [t for t in tags if isinstance(t, list) and t and all(isinstance(x, str) for x in t) and t[0] == name]


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _newest_first(item):
    """Sort key: newest first; on a tie the lowest id wins (NIP-01)."""
    return (-item.get("created_at", 0), str(item.get("id", "")))


def newest_per_key(items, key):
    """The newest item for each value of items[key], newest first."""
    best = {}
    for item in items:
        who = item.get(key)
        if who not in best or _newest_first(item) < _newest_first(best[who]):
            best[who] = item
    return sorted(best.values(), key=_newest_first)


def parse_review(event, author, app_id):
    """{reviewer, rating, text, created_at, id} for a valid review of the app, else None. Valid: kind 1111,
    exactly one 'rating' tag whose value is one of "1".."5", exactly one 'A' tag equal to the app's coordinate."""
    if not isinstance(event, dict) or event.get("kind") != KIND_COMMENT:
        return None
    reviewer = normalize_key(event.get("pubkey"))
    text, created_at, eid = event.get("content"), event.get("created_at"), event.get("id")
    if reviewer is None or not isinstance(text, str) or not _is_int(created_at) or not isinstance(eid, str):
        return None
    ratings = _tags(event, "rating")
    if len(ratings) != 1 or len(ratings[0]) < 2 or ratings[0][1] not in RATINGS:
        return None
    where = _tags(event, "A")
    if len(where) != 1 or len(where[0]) < 2 or where[0][1] != coordinate(author, app_id):
        return None
    return {"reviewer": reviewer, "rating": int(ratings[0][1]), "text": text, "created_at": created_at, "id": eid}


def parse_reviews(events, author, app_id):
    """The valid reviews among `events`, the newest one per reviewer key, newest first. A malformed review is
    ignored (it does not replace an older valid one)."""
    parsed = (parse_review(e, author, app_id) for e in events)
    return newest_per_key([r for r in parsed if r is not None], "reviewer")


def parse_follow_list(events):
    """{author hex: frozenset of followed hex keys} from NIP-02 follow lists (kind 3): the newest list of each
    author wins, 'p' tags with anything but a 64-hex key are ignored."""
    lists = []
    for event in events:
        if not isinstance(event, dict) or event.get("kind") != KIND_FOLLOWS:
            continue
        owner, created_at = normalize_key(event.get("pubkey")), event.get("created_at")
        if owner is None or not _is_int(created_at) or not isinstance(event.get("tags"), list):
            continue
        follows = frozenset(k for k in (normalize_key(t[1]) for t in _tags(event, "p") if len(t) >= 2) if k)
        lists.append({"owner": owner, "created_at": created_at, "id": str(event.get("id", "")), "follows": follows})
    return {item["owner"]: item["follows"] for item in newest_per_key(lists, "owner")}


def _group(reviews):
    ratings = [r["rating"] for r in reviews]
    return {"count": len(reviews), "mean": sum(ratings) / len(ratings) if ratings else None,
            "reviews": list(reviews)}


def score(reviews, roots, follows_of, app_author=None):
    """Weigh `reviews` (from parse_reviews) by who wrote them. `roots`: the user's own keys; `follows_of`:
    {key: keys it follows}, of which only the roots' lists are used. Returns {"score": float or None,
    "trusted", "second", "others", "author"}, each of the four a {"count", "mean", "reviews"}. The app author's
    review goes to "author" whoever else they are, and "others" never enter the score."""
    root_set = {k for k in (normalize_key(r) for r in roots) if k}
    author = normalize_key(app_author) if app_author else None
    followed = set()
    for root, follows in (follows_of or {}).items():
        if normalize_key(root) in root_set:
            followed.update(k for k in (normalize_key(f) for f in follows) if k)
    groups = {"trusted": [], "second": [], "others": [], "author": []}
    for review in newest_per_key(reviews, "reviewer"):
        who = review["reviewer"]
        if who == author:
            groups["author"].append(review)
        elif who in root_set:
            groups["trusted"].append(review)
        elif who in followed:
            groups["second"].append(review)
        else:
            groups["others"].append(review)
    result = {name: _group(items) for name, items in groups.items()}
    weight = WEIGHT_TRUSTED * result["trusted"]["count"] + WEIGHT_SECOND * result["second"]["count"]
    total = (WEIGHT_TRUSTED * sum(r["rating"] for r in groups["trusted"])
             + WEIGHT_SECOND * sum(r["rating"] for r in groups["second"]))
    result["score"] = total / weight if weight else None
    return result
