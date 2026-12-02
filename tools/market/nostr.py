"""Nostr primitives for revive-market, Python 3 standard library only.

    - secp256k1 and BIP-340 Schnorr signatures (the BIP's reference algorithm)
    - NIP-01 events: id, signing, full verification
    - NIP-19 bech32 npub / nsec

ponytail: the signer below is plain Python integer arithmetic, so it is NOT constant-time and can leak the
secret key through timing. That is fine for a command line tool signing on the user's own device; the upgrade
path, if signing ever runs somewhere an attacker can time it, is libsecp256k1 through ctypes.
"""
import hashlib
import json
import os
import time

P = 2**256 - 2**32 - 977
N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141
G = (0x79BE667EF9DCBBAC55A06295CE870B07029BFCDB2DCE28D959F2815B16F81798,
     0x483ADA7726A3C4655DA4FBFC0E1108A8FD17B448A68554199C47D08FFB10D4B8)


# ---------------------------------------------------------------- secp256k1

def point_add(p1, p2):
    """Affine addition; None is the point at infinity."""
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    if p1[0] == p2[0] and p1[1] != p2[1]:
        return None
    if p1 == p2:
        lam = 3 * p1[0] * p1[0] * pow(2 * p1[1], P - 2, P) % P
    else:
        lam = (p2[1] - p1[1]) * pow(p2[0] - p1[0], P - 2, P) % P
    x3 = (lam * lam - p1[0] - p2[0]) % P
    return (x3, (lam * (p1[0] - x3) - p1[1]) % P)


def _jac_double(a):
    """Jacobian doubling on y^2 = x^3 + 7; None is infinity."""
    if a is None or a[1] == 0:
        return None
    x, y, z = a
    s = 4 * x * y * y % P
    m = 3 * x * x % P
    x3 = (m * m - 2 * s) % P
    return (x3, (m * (s - x3) - 8 * pow(y, 4, P)) % P, 2 * y * z % P)


def _jac_add(a, b):
    if a is None:
        return b
    if b is None:
        return a
    z1s, z2s = a[2] * a[2] % P, b[2] * b[2] % P
    u1, u2 = a[0] * z2s % P, b[0] * z1s % P
    s1, s2 = a[1] * z2s * b[2] % P, b[1] * z1s * a[2] % P
    if u1 == u2:
        return _jac_double(a) if s1 == s2 else None
    h, r = (u2 - u1) % P, (s2 - s1) % P
    h2 = h * h % P
    h3 = h * h2 % P
    x3 = (r * r - h3 - 2 * u1 * h2) % P
    return (x3, (r * (u1 * h2 - x3) - s1 * h3) % P, h * a[2] * b[2] % P)


def point_mul(point, k):
    """k * point (affine in, affine out). Jacobian inside: no modular inverse per step, one at the end."""
    if point is None:
        return None
    # acc starts at infinity (None); base walks through point, 2*point, 4*point, ...
    acc, base = None, (point[0], point[1], 1)
    while k:
        if k & 1:
            acc = _jac_add(acc, base)
        base = _jac_double(base)
        k >>= 1
    if acc is None:
        return None
    zinv = pow(acc[2], P - 2, P)
    return (acc[0] * zinv * zinv % P, acc[1] * zinv * zinv * zinv % P)


def bytes_from_int(x):
    return x.to_bytes(32, "big")


def int_from_bytes(b):
    return int.from_bytes(b, "big")


def bytes_from_point(point):
    return bytes_from_int(point[0])


def has_even_y(point):
    return point[1] % 2 == 0


def lift_x(x):
    """The curve point with this x and an even y, or None when x is not on the curve."""
    if x >= P:
        return None
    y_sq = (pow(x, 3, P) + 7) % P
    y = pow(y_sq, (P + 1) // 4, P)
    if pow(y, 2, P) != y_sq:
        return None
    return (x, y if y % 2 == 0 else P - y)


def tagged_hash(tag, data):
    th = hashlib.sha256(tag.encode()).digest()
    return hashlib.sha256(th + th + data).digest()


# ---------------------------------------------------------------- BIP-340

def pubkey_from_secret(seckey):
    """32-byte secret key -> 32-byte x-only public key."""
    d0 = int_from_bytes(seckey)
    if len(seckey) != 32 or not 1 <= d0 <= N - 1:
        raise ValueError("the secret key must be an integer in [1, n-1], 32 bytes")
    return bytes_from_point(point_mul(G, d0))


def schnorr_sign(msg, seckey, aux_rand=None):
    """BIP-340 signature (64 bytes) of `msg`. aux_rand: 32 bytes, default os.urandom(32)."""
    if aux_rand is None:
        aux_rand = os.urandom(32)
    if len(aux_rand) != 32:
        raise ValueError("aux_rand must be 32 bytes")
    d0 = int_from_bytes(seckey)
    if len(seckey) != 32 or not 1 <= d0 <= N - 1:
        raise ValueError("the secret key must be an integer in [1, n-1], 32 bytes")
    pub = point_mul(G, d0)
    d = d0 if has_even_y(pub) else N - d0
    t = bytes_from_int(d ^ int_from_bytes(tagged_hash("BIP0340/aux", aux_rand)))
    k0 = int_from_bytes(tagged_hash("BIP0340/nonce", t + bytes_from_point(pub) + msg)) % N
    if k0 == 0:
        raise RuntimeError("nonce is zero, try again")
    r_point = point_mul(G, k0)
    k = k0 if has_even_y(r_point) else N - k0
    e = int_from_bytes(tagged_hash("BIP0340/challenge",
                                   bytes_from_point(r_point) + bytes_from_point(pub) + msg)) % N
    sig = bytes_from_point(r_point) + bytes_from_int((k + e * d) % N)
    if not schnorr_verify(msg, bytes_from_point(pub), sig):
        raise RuntimeError("the created signature does not verify")
    return sig


def schnorr_verify(msg, pubkey, sig):
    """True when `sig` is a valid BIP-340 signature of `msg` for the x-only `pubkey`."""
    if len(pubkey) != 32 or len(sig) != 64:
        return False
    pub = lift_x(int_from_bytes(pubkey))
    r = int_from_bytes(sig[0:32])
    s = int_from_bytes(sig[32:64])
    if pub is None or r >= P or s >= N:
        return False
    e = int_from_bytes(tagged_hash("BIP0340/challenge", sig[0:32] + pubkey + msg)) % N
    r_point = point_add(point_mul(G, s), point_mul(pub, N - e))
    return r_point is not None and has_even_y(r_point) and r_point[0] == r


# ---------------------------------------------------------------- NIP-01 events

def serialize_event(pubkey, created_at, kind, tags, content):
    """The exact byte string NIP-01 hashes: [0,pubkey,created_at,kind,tags,content], compact, UTF-8."""
    return json.dumps([0, pubkey, created_at, kind, tags, content],
                      ensure_ascii=False, separators=(",", ":")).encode("utf-8")


def event_id(pubkey, created_at, kind, tags, content):
    return hashlib.sha256(serialize_event(pubkey, created_at, kind, tags, content)).hexdigest()


def sign_event(seckey, kind, tags, content="", created_at=None):
    """A complete NIP-01 event dict, signed with the 32-byte `seckey` (fresh random aux_rand)."""
    pubkey = pubkey_from_secret(seckey).hex()
    created_at = int(time.time()) if created_at is None else created_at
    tags = [list(t) for t in tags]
    eid = event_id(pubkey, created_at, kind, tags, content)
    sig = schnorr_sign(bytes.fromhex(eid), seckey, os.urandom(32)).hex()
    return {"id": eid, "pubkey": pubkey, "created_at": created_at, "kind": kind,
            "tags": tags, "content": content, "sig": sig}


def _is_hex(value, length):
    return (isinstance(value, str) and len(value) == length
            and all(c in "0123456789abcdef" for c in value))


def check_event(event):
    """Everything wrong with `event` as a list of messages; an empty list means id and signature are valid."""
    if not isinstance(event, dict):
        return ["the event is not a JSON object"]
    problems = []
    for key, kind in (("id", str), ("pubkey", str), ("created_at", int), ("kind", int),
                      ("tags", list), ("content", str), ("sig", str)):
        value = event.get(key)
        if not isinstance(value, kind) or (kind is int and isinstance(value, bool)):
            problems.append("field '%s' is missing or has the wrong type" % key)
    if problems:
        return problems
    if not all(isinstance(t, list) and all(isinstance(x, str) for x in t) for t in event["tags"]):
        return ["tags must be a list of lists of strings"]
    if not _is_hex(event["pubkey"], 64):
        problems.append("pubkey is not 64 lowercase hex characters")
    if not _is_hex(event["id"], 64):
        problems.append("id is not 64 lowercase hex characters")
    if not _is_hex(event["sig"], 128):
        problems.append("sig is not 128 lowercase hex characters")
    if problems:
        return problems
    try:
        expected = event_id(event["pubkey"], event["created_at"], event["kind"], event["tags"], event["content"])
    except UnicodeEncodeError:  # a lone surrogate (legal as a JSON escape) has no UTF-8 form
        return problems + ["content or tags hold text that is not valid Unicode"]
    if expected != event["id"]:
        problems.append("id does not match the event content (the event was changed)")
    if not schnorr_verify(bytes.fromhex(event["id"]), bytes.fromhex(event["pubkey"]), bytes.fromhex(event["sig"])):
        problems.append("signature is not valid for this id and pubkey")
    return problems


def verify_event(event):
    return not check_event(event)


# ---------------------------------------------------------------- NIP-19 (bech32)

CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"


def _polymod(values):
    gen = (0x3B6A57B2, 0x26508E6D, 0x1EA119FA, 0x3D4233DD, 0x2A1462B3)
    chk = 1
    for v in values:
        top = chk >> 25
        chk = (chk & 0x1FFFFFF) << 5 ^ v
        for i in range(5):
            chk ^= gen[i] if (top >> i) & 1 else 0
    return chk


def _hrp_expand(hrp):
    return [ord(c) >> 5 for c in hrp] + [0] + [ord(c) & 31 for c in hrp]


def _convertbits(data, frombits, tobits, pad):
    acc, bits, out = 0, 0, []
    maxv = (1 << tobits) - 1
    for value in data:
        if value < 0 or value >> frombits:
            raise ValueError("invalid value")
        acc = (acc << frombits) | value
        bits += frombits
        while bits >= tobits:
            bits -= tobits
            out.append((acc >> bits) & maxv)
        acc &= (1 << bits) - 1
    if pad:
        if bits:
            out.append((acc << (tobits - bits)) & maxv)
    elif bits >= frombits or (acc << (tobits - bits)) & maxv:
        raise ValueError("invalid padding")
    return out


def bech32_encode(hrp, data):
    values = _convertbits(data, 8, 5, True)
    chk = _polymod(_hrp_expand(hrp) + values + [0] * 6) ^ 1
    checksum = [(chk >> 5 * (5 - i)) & 31 for i in range(6)]
    return hrp + "1" + "".join(CHARSET[d] for d in values + checksum)


def bech32_decode(text):
    """'npub1...' -> (hrp, bytes); ValueError on a bad character, case mix or checksum."""
    if text != text.lower() and text != text.upper():
        raise ValueError("mixed case")
    text = text.lower()
    pos = text.rfind("1")
    if pos < 1 or pos + 7 > len(text):
        raise ValueError("bad bech32 string")
    hrp, rest = text[:pos], text[pos + 1:]
    if any(ord(c) < 33 or ord(c) > 126 for c in hrp) or any(c not in CHARSET for c in rest):
        raise ValueError("invalid character")
    values = [CHARSET.find(c) for c in rest]
    if _polymod(_hrp_expand(hrp) + values) != 1:
        raise ValueError("bad checksum")
    return hrp, bytes(_convertbits(values[:-6], 5, 8, False))


def _nip19_encode(hrp, raw):
    if len(raw) != 32:
        raise ValueError("%s needs 32 bytes" % hrp)
    return bech32_encode(hrp, raw)


def _nip19_decode(hrp, text):
    got, raw = bech32_decode(text.strip())
    if got != hrp or len(raw) != 32:
        raise ValueError("not a valid %s" % hrp)
    return raw


def npub_encode(pubkey):
    return _nip19_encode("npub", pubkey)


def npub_decode(text):
    return _nip19_decode("npub", text)


def nsec_encode(seckey):
    return _nip19_encode("nsec", seckey)


def nsec_decode(text):
    return _nip19_decode("nsec", text)
