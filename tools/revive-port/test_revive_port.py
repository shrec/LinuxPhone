"""Tests for revive-port: tiny synthetic dex files, binary manifests and APK zips are built in memory."""
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import struct
import tempfile
import unittest
import uuid
import zipfile
from pathlib import Path

_spec = importlib.util.spec_from_file_location("revive_port", Path(__file__).with_name("revive-port.py"))
rp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rp)

OBJECT = "Ljava/lang/Object;"
VIEW = "Landroid/view/View;"
TEXTVIEW = "Landroid/widget/TextView;"
INSETS = "Landroid/view/WindowInsets;"


# ---------------------------------------------------------------- builders

def _uleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def build_dex(classes, refs=()):
    """classes: [(descriptor, super or None, [interfaces], [(method name, signature)])]; refs: [(class, name, sig)]
    for methods that are only referenced. Names starting with '<' go to the direct list, the rest to the virtual one."""
    methods = [(c, n, s) for c, _, _, ms in classes for n, s in ms] + list(refs)
    strings, types, protos = {}, {}, {}

    def sidx(s):
        return strings.setdefault(s, len(strings))

    def tidx(t):
        sidx(t)
        return types.setdefault(t, len(types))

    def pidx(sig):
        if sig not in protos:
            params = re.findall(r"\[*(?:[BCDFIJSZ]|L[^;]+;)", sig[1:sig.index(")")])
            ret = sig[sig.index(")") + 1:]
            sidx("".join("L" if t[0] in "L[" else t for t in [ret] + params))
            tidx(ret)
            for p in params:
                tidx(p)
            protos[sig] = len(protos)
        return protos[sig]

    for c, sup, ifaces, _ in classes:
        tidx(c)
        if sup:
            tidx(sup)
        for i in ifaces:
            tidx(i)
    method_rows = [(tidx(c), pidx(s), sidx(n)) for c, n, s in methods]
    n_s, n_t, n_p, n_m, n_c = len(strings), len(types), len(protos), len(methods), len(classes)
    off_t = 0x70 + 4 * n_s
    off_p = off_t + 4 * n_t
    off_m = off_p + 12 * n_p
    off_c = off_m + 8 * n_m
    base = off_c + 32 * n_c
    data = bytearray()

    def put(b):
        off = base + len(data)
        data.extend(b)
        return off

    def type_list(ts):
        return put(struct.pack("<I%dH" % len(ts), len(ts), *[types[t] for t in ts])) if ts else 0

    str_offs = [put(_uleb(len(s)) + s.encode() + b"\0") for s in strings]
    proto_rows = []
    for sig in protos:
        params = re.findall(r"\[*(?:[BCDFIJSZ]|L[^;]+;)", sig[1:sig.index(")")])
        ret = sig[sig.index(")") + 1:]
        shorty = "".join("L" if t[0] in "L[" else t for t in [ret] + params)
        proto_rows.append((strings[shorty], types[ret], type_list(params)))
    class_rows, k = [], 0
    for c, sup, ifaces, ms in classes:
        direct = [k + j for j, (n, _) in enumerate(ms) if n.startswith("<")]
        virtual = [k + j for j, (n, _) in enumerate(ms) if not n.startswith("<")]
        k += len(ms)
        cdata = 0
        if ms:
            body = _uleb(0) + _uleb(0) + _uleb(len(direct)) + _uleb(len(virtual))
            for lst in (direct, virtual):
                prev = 0
                for idx in lst:
                    body += _uleb(idx - prev) + _uleb(1) + _uleb(0)
                    prev = idx
            cdata = put(body)
        class_rows.append((types[c], 1, types[sup] if sup else rp.NO_INDEX, type_list(ifaces), rp.NO_INDEX, 0, cdata, 0))
    header = bytearray(0x70)
    header[0:8] = b"dex\n035\0"
    struct.pack_into("<I", header, 32, base + len(data))
    struct.pack_into("<I", header, 36, 0x70)
    struct.pack_into("<I", header, 40, 0x12345678)
    struct.pack_into("<12I", header, 0x38, n_s, 0x70, n_t, off_t, n_p, off_p, 0, 0, n_m, off_m, n_c, off_c)
    out = bytes(header)
    out += b"".join(struct.pack("<I", o) for o in str_offs)
    out += b"".join(struct.pack("<I", strings[t]) for t in types)
    out += b"".join(struct.pack("<III", *r) for r in proto_rows)
    out += b"".join(struct.pack("<HHI", *r) for r in method_rows)
    out += b"".join(struct.pack("<8I", *r) for r in class_rows)
    return out + bytes(data)


def build_axml(root, utf8=False):
    """root: (tag, {attr: value}, [children]). Attribute names with 'android:' get the android namespace.
    str -> TYPE_STRING, bool -> TYPE_INT_BOOLEAN, int -> TYPE_INT_DEC."""
    strings = {}

    def sidx(s):
        return strings.setdefault(s, len(strings))

    uri = sidx("http://schemas.android.com/apk/res/android")
    prefix = sidx("android")
    body = struct.pack("<HHIIiii", 0x100, 16, 24, 1, -1, prefix, uri)

    def emit(node):
        tag, attrs, children = node
        packed = b""
        for key, value in attrs.items():
            ns = uri if key.startswith("android:") else -1
            name = sidx(key.split(":")[-1])
            if isinstance(value, bool):
                raw, dtype, data = -1, 0x12, 0xFFFFFFFF if value else 0
            elif isinstance(value, Ref):  # @0x7f... : a reference into resources.arsc
                raw, dtype, data = -1, 0x01, int(value)
            elif isinstance(value, int):
                raw, dtype, data = -1, 0x10, value
            else:
                raw = sidx(value)
                dtype, data = 0x03, raw
            packed += struct.pack("<iiiHBBI", ns, name, raw, 8, 0, dtype, data)
        t = sidx(tag)
        out = struct.pack("<HHIIiiiHHHHHH", 0x102, 16, 36 + len(packed), 1, -1, -1, t, 20, 20, len(attrs), 0, 0, 0)
        out += packed
        for child in children:
            out += emit(child)
        return out + struct.pack("<HHIIiii", 0x103, 16, 24, 1, -1, -1, t)

    body += emit(root) + struct.pack("<HHIIiii", 0x101, 16, 24, 1, -1, prefix, uri)
    blobs = []
    for s in strings:
        if utf8:
            b = s.encode("utf-8")
            blobs.append(bytes([len(s), len(b)]) + b + b"\0")
        else:
            blobs.append(struct.pack("<H", len(s)) + s.encode("utf-16-le") + b"\0\0")
    offsets, pos = [], 0
    for b in blobs:
        offsets.append(pos)
        pos += len(b)
    blob = b"".join(blobs)
    blob += b"\0" * (-len(blob) % 4)
    start = 28 + 4 * len(blobs)
    pool = struct.pack("<HHIIIIII", 0x001, 28, start + len(blob), len(blobs), 0, 0x100 if utf8 else 0, start, 0)
    pool += b"".join(struct.pack("<I", o) for o in offsets) + blob
    return struct.pack("<HHI", 0x003, 8, 8 + len(pool) + len(body)) + pool + body


class Ref(int):
    """An attribute value that is a resource reference (TYPE_REFERENCE) for build_axml: Ref(0x7F020000)."""


def _pool(strings, utf8=False):
    """A string pool chunk (UTF-8 strings must be shorter than 128 bytes here)."""
    blobs = []
    for s in strings:
        if utf8:
            b = s.encode("utf-8")
            blobs.append(bytes([len(s), len(b)]) + b + b"\0")
        else:
            blobs.append(struct.pack("<H", len(s)) + s.encode("utf-16-le") + b"\0\0")
    offsets, pos = [], 0
    for b in blobs:
        offsets.append(pos)
        pos += len(b)
    blob = b"".join(blobs)
    blob += b"\0" * (-len(blob) % 4)
    start = 28 + 4 * len(blobs)
    pool = struct.pack("<HHIIIIII", 0x001, 28, start + len(blob), len(blobs), 0, 0x100 if utf8 else 0, start, 0)
    return pool + b"".join(struct.pack("<I", o) for o in offsets) + blob


def build_arsc(types, package_id=0x7F, utf8=False):
    """A minimal valid resources.arsc with one package.
    types: [(type name, [(entry name, [(config, value), ...])])]; type ids are 1, 2, ... and entry ids 0, 1, ...
    config: None (the default configuration) or {"language": "ka", "country": "GE", "density": 320}.
    value: ("string", text) and ("file", path) (both TYPE_STRING, the text lives in the global pool),
    ("ref", resource id), ("int", n), or "complex" (a bag entry)."""
    global_strings, key_strings, chunks = [], [], b""

    def gidx(s):
        if s not in global_strings:
            global_strings.append(s)
        return global_strings.index(s)

    def kidx(s):
        if s not in key_strings:
            key_strings.append(s)
        return key_strings.index(s)

    def ckey(config):
        return tuple(sorted((config or {}).items()))

    for type_id, (_name, entries) in enumerate(types, 1):
        configs = []
        for _entry, variants in entries:
            for config, _value in variants:
                if ckey(config) not in configs:
                    configs.append(ckey(config))
        chunks += struct.pack("<HHIBBHI", 0x202, 16, 16 + 4 * len(entries), type_id, 0, 0, len(entries))
        chunks += b"\0" * (4 * len(entries))  # RES_TABLE_TYPE_SPEC_TYPE: no change flags
        for key in configs:
            cfg = dict(key)
            config = struct.pack("<IHH2s2sBBH", 64, 0, 0, cfg.get("language", "").encode().ljust(2, b"\0"),
                                 cfg.get("country", "").encode().ljust(2, b"\0"), 0, 0, cfg.get("density", 0))
            body, offsets = b"", []
            for entry, variants in entries:
                row = None
                for variant_config, value in variants:
                    if ckey(variant_config) != key:
                        continue
                    if value == "complex":
                        row = struct.pack("<HHIII", 16, 1, kidx(entry), 0, 0)  # FLAG_COMPLEX, parent, no items
                        continue
                    kind, content = value
                    dtype, data = {"string": (0x03, lambda: gidx(content)), "file": (0x03, lambda: gidx(content)),
                                   "ref": (0x01, lambda: content), "int": (0x10, lambda: content)}[kind]
                    row = struct.pack("<HHI", 8, 0, kidx(entry)) + struct.pack("<HBBI", 8, 0, dtype, data())
                if row is None:
                    offsets.append(rp.NO_INDEX)
                else:
                    offsets.append(len(body))
                    body += row
            header = struct.pack("<HHIBBHII", 0x201, 84, 84 + 4 * len(entries) + len(body), type_id, 0, 0,
                                 len(entries), 84 + 4 * len(entries))
            chunks += header + config.ljust(64, b"\0")
            chunks += b"".join(struct.pack("<I", o) for o in offsets) + body
    type_pool = _pool([name for name, _ in types], utf8)
    key_pool = _pool(key_strings, utf8)
    package = struct.pack("<HHII", 0x200, 288, 288 + len(type_pool) + len(key_pool) + len(chunks), package_id)
    package += "com.example.app".encode("utf-16-le").ljust(256, b"\0")
    package += struct.pack("<IIIII", 288, len(types), 288 + len(type_pool), len(key_strings), 0)
    package += type_pool + key_pool + chunks
    pool = _pool(global_strings, utf8)
    return struct.pack("<HHII", 0x002, 12, 12 + len(pool) + len(package), 1) + pool + package


def manifest_tree():
    main_filter = ("intent-filter", {}, [("action", {"android:name": "android.intent.action.MAIN"}, []),
                                         ("category", {"android:name": "android.intent.category.LAUNCHER"}, [])])
    return ("manifest", {"package": "com.example.app"}, [
        ("uses-sdk", {"android:minSdkVersion": 21, "android:targetSdkVersion": 33}, []),
        ("uses-permission", {"android:name": "android.permission.INTERNET"}, []),
        ("uses-permission", {"android:name": "android.permission.CAMERA"}, []),
        ("application", {"android:allowBackup": True}, [
            ("activity", {"android:name": ".Settings"}, [
                ("intent-filter", {}, [("action", {"android:name": "android.intent.action.MAIN"}, [])])]),
            ("activity", {"android:name": ".ui.Main"}, [main_filter]),
        ]),
    ])


def make_zip(entries):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for name, data in entries.items():
            z.writestr(name, data)
    buf.seek(0)
    return buf


# Signing certificates: a certificate is any DER blob here, the reader only hashes it.

def lp(data):
    """A little-endian u32 length followed by the bytes."""
    return struct.pack("<I", len(data)) + data


def der(tag, content):
    n = len(content)
    if n < 0x80:
        length = bytes([n])
    else:
        raw = n.to_bytes((n.bit_length() + 7) // 8, "big")
        length = bytes([0x80 | len(raw)]) + raw
    return bytes([tag]) + length + content


def sha(data):
    return hashlib.sha256(data).hexdigest()


CERT_A = der(0x30, bytes(range(200)))  # a known DER SEQUENCE (long length form)
CERT_B = der(0x30, b"another certificate " * 3)  # short length form


def scheme_value(signers, v3=False):
    """The value of a v2 (or v3) scheme block: one signer per list of certificates (DER)."""
    out = b""
    for certs in signers:
        signed = lp(b"") + lp(b"".join(lp(c) for c in certs))  # digests, certificates
        signed += (struct.pack("<II", 24, 0x7FFFFFFF) if v3 else b"") + lp(b"")  # [v3: SDK range,] attributes
        out += lp(lp(signed) + lp(b"") + lp(b"public key"))  # signed data, signatures, public key
    return lp(out)


def signed_apk(blocks, extra=None, base=None):
    """An APK (zip) with the `base` entries (default: a dummy manifest), the `extra` entries and, when `blocks`
    ({id: value}) is not empty, an APK Signing Block inserted before the central directory (whose offset is fixed
    up in the EOCD)."""
    entries = dict(base) if base is not None else {"AndroidManifest.xml": b"manifest"}
    entries.update(extra or {})
    data = make_zip(entries).getvalue()
    if not blocks:
        return data
    pairs = b"".join(struct.pack("<QI", len(value) + 4, ident) + value for ident, value in blocks.items())
    size = len(pairs) + 24
    block = struct.pack("<Q", size) + pairs + struct.pack("<Q", size) + b"APK Sig Block 42"
    eocd = data.rfind(b"PK\x05\x06")
    cd = struct.unpack_from("<I", data, eocd + 16)[0]
    return data[:cd] + block + data[cd:eocd + 16] + struct.pack("<I", cd + len(block)) + data[eocd + 20:]


def pkcs7(cert):
    """A minimal DER PKCS#7 SignedData holding `cert` as its only certificate."""
    signed = der(0x30, der(0x02, b"\x01") + der(0x31, b"") + der(0x30, der(0x06, b"\x2a\x86\x48\x86\xf7\x0d\x01\x07\x01"))
                 + der(0xA0, cert) + der(0x31, b""))
    return der(0x30, der(0x06, b"\x2a\x86\x48\x86\xf7\x0d\x01\x07\x02") + der(0xA0, signed))


def atl_dex():
    return build_dex([
        (VIEW, OBJECT, [], [("<init>", "()V"), ("setAlpha", "(F)V"), ("setVisibility", "(I)V")]),
        (TEXTVIEW, VIEW, [], [("setText", "(Ljava/lang/CharSequence;)V")]),
        (INSETS, OBJECT, [], [("consumeSystemWindowInsets", "()" + INSETS)]),
        ("Landroid/util/Weird;", "Ljava/util/ArrayList;", [], []),
        ("Landroid/os/Handler;", OBJECT, ["Landroid/os/Callback;"], []),
        ("Landroid/os/Callback;", OBJECT, [], [("handle", "()V")]),
    ])


# ---------------------------------------------------------------- tests

class DexTests(unittest.TestCase):
    def test_round_trip(self):
        dex = rp.parse_dex(build_dex(
            [(VIEW, OBJECT, ["Landroid/os/Callback;"], [("<init>", "()V"), ("setAlpha", "(F)V"), ("go", "(II)I")])],
            refs=[(INSETS, "inset", "(IIII)" + INSETS)]))
        view = dex["classes"][VIEW]
        self.assertEqual(view["super"], OBJECT)
        self.assertEqual(view["interfaces"], ["Landroid/os/Callback;"])
        # the direct list (<init>) and the virtual list restart their index diffs: all three must be found
        self.assertEqual(view["methods"], {("<init>", "()V"), ("setAlpha", "(F)V"), ("go", "(II)I")})
        self.assertIn((INSETS, "inset", "(IIII)" + INSETS), dex["method_refs"])
        self.assertIn("Landroid/os/Callback;", dex["types"])

    def test_class_without_data_and_without_superclass(self):
        dex = rp.parse_dex(build_dex([("Lfoo/Bar;", None, [], [])]))
        self.assertEqual(dex["classes"]["Lfoo/Bar;"], {"super": None, "interfaces": [], "methods": set()})

    def test_not_a_dex(self):
        with self.assertRaises(ValueError):
            rp.parse_dex(b"PK\x03\x04" + b"\0" * 200)


class MissingApiTests(unittest.TestCase):
    def missing(self, refs, classes=()):
        app = rp.parse_dex(build_dex(list(classes), refs=refs))
        atl = rp.parse_dex(atl_dex())["classes"]
        return rp.find_missing(app, atl)

    def by_class(self, result):
        return {e["class"]: e for e in result["classes"]}

    def test_superclass_aware_lookup(self):
        r = self.missing([(TEXTVIEW, "setAlpha", "(F)V"), (TEXTVIEW, "setText", "(Ljava/lang/CharSequence;)V"),
                          (TEXTVIEW, "setVisibility", "(I)V"), (TEXTVIEW, "hashCode", "()I")])
        self.assertEqual(r["total_methods"], 0)

    def test_missing_method_is_reported(self):
        r = self.missing([(INSETS, "inset", "(IIII)" + INSETS), (TEXTVIEW, "setNope", "()V"),
                          (INSETS, "consumeSystemWindowInsets", "()" + INSETS)])
        entries = self.by_class(r)
        self.assertEqual(entries["android.view.WindowInsets"]["methods"], ["inset(IIII)Landroid/view/WindowInsets;"])
        self.assertFalse(entries["android.view.WindowInsets"]["class_missing"])
        self.assertEqual(entries["android.widget.TextView"]["methods"], ["setNope()V"])
        self.assertEqual(r["total_methods"], 2)

    def test_class_atl_does_not_define(self):
        r = self.missing([("Landroid/gesture/Gesture;", "a", "()V"), ("Landroid/gesture/Gesture;", "b", "()V")])
        entry = self.by_class(r)["android.gesture.Gesture"]
        self.assertTrue(entry["class_missing"])
        self.assertEqual(entry["count"], 2)
        self.assertEqual(r["total_classes"], 1)

    def test_androidx_and_app_defined_android_classes_are_ignored(self):
        r = self.missing([("Landroidx/core/Foo;", "x", "()V"), ("Landroid/support/v4/Bar;", "baz", "()V")],
                         classes=[("Landroid/support/v4/Bar;", OBJECT, [], [("baz", "()V")])])
        self.assertEqual(r["classes"], [])

    def test_unverifiable_and_unchecked(self):
        r = self.missing([("Landroid/util/Weird;", "size", "()I"), ("Landroid/system/Os;", "getenv", "()V")])
        self.assertEqual(r["classes"], [])
        self.assertEqual((r["unverified"], r["not_checked"]), (1, 1))

    def test_interfaces_are_walked(self):
        r = self.missing([("Landroid/os/Handler;", "handle", "()V"), ("Landroid/os/Handler;", "other", "()V")])
        self.assertEqual(self.by_class(r)["android.os.Handler"]["methods"], ["other()V"])

    def test_constructors_are_not_inherited(self):
        atl = rp.parse_dex(build_dex([
            ("Landroid/app/Notification;", "Landroid/app/Super;", [], [("<init>", "()V")]),
            ("Landroid/app/Super;", OBJECT, [], [("<init>", "(ILjava/lang/CharSequence;J)V"), ("<init>", "(I)V")]),
        ]))["classes"]
        app = rp.parse_dex(build_dex([], refs=[("Landroid/app/Notification;", "<init>", "(I)V"),
                                               ("Landroid/app/Notification;", "<init>", "(ILjava/lang/CharSequence;J)V"),
                                               ("Landroid/app/Notification;", "<init>", "()V")]))
        r = rp.find_missing(app, atl)
        self.assertEqual(self.by_class(r)["android.app.Notification"]["methods"],
                         ["<init>(I)V", "<init>(ILjava/lang/CharSequence;J)V"])
        self.assertEqual(rp.lookup(atl, "Landroid/app/Notification;", "<clinit>", "()V"), "missing")

    def test_methods_called_through_the_apps_own_subclass(self):
        activity = "Landroid/app/Activity;"
        atl = rp.parse_dex(build_dex([(activity, OBJECT, [], [("setContentView", "(I)V")])]))["classes"]
        mine, base = "Lcom/app/MyActivity;", "Lcom/app/BaseActivity;"
        classes = [(mine, base, [], [("<init>", "()V"), ("bar", "()V")]), (base, activity, [], [("baseOnly", "()V")])]
        refs = [(mine, "foo", "()V"), (mine, "bar", "()V"), (mine, "baseOnly", "()V"), (mine, "setContentView", "(I)V"),
                (mine, "hashCode", "()I"), (mine, "<init>", "()V")]
        app = rp.parse_dex(build_dex(classes, refs=refs))
        r = rp.find_missing(app, atl)
        entries = self.by_class(r)
        self.assertEqual(list(entries), ["android.app.Activity"])  # reported under the android ancestor
        self.assertEqual(entries["android.app.Activity"]["methods"], ["foo()V"])
        self.assertFalse(entries["android.app.Activity"]["class_missing"])
        self.assertEqual(r["total_methods"], 1)

    def test_app_subclass_of_java_class_is_unverified_not_missing(self):
        mine = "Lcom/app/MyList;"
        app = rp.parse_dex(build_dex([(mine, "Ljava/util/ArrayList;", [], [])], refs=[(mine, "size", "()I")]))
        r = rp.find_missing(app, rp.parse_dex(atl_dex())["classes"])
        self.assertEqual((r["classes"], r["unverified"]), ([], 1))

    def test_play_services(self):
        app = rp.parse_dex(build_dex([], refs=[("Lcom/google/android/gms/maps/MapView;", "a", "()V"),
                                               ("Lcom/google/firebase/FirebaseApp;", "b", "()V"),
                                               ("Lcom/google/gson/Gson;", "c", "()V")]))
        play = rp.find_play_services(app)
        self.assertTrue(play["found"])
        self.assertEqual(play["packages"], ["com.google.android.gms.maps", "com.google.firebase"])
        self.assertEqual(play["type_count"], 2)


class ManifestTests(unittest.TestCase):
    def check(self, utf8):
        info = rp.manifest_info(rp.parse_axml(build_axml(manifest_tree(), utf8=utf8)))
        self.assertEqual(info["package"], "com.example.app")
        self.assertEqual((info["min_sdk"], info["target_sdk"]), (21, 33))
        self.assertEqual(info["launcher"], "com.example.app.ui.Main")  # .Settings has MAIN but no LAUNCHER
        self.assertEqual(info["permissions"], ["android.permission.CAMERA", "android.permission.INTERNET"])

    def test_utf16_pool(self):
        self.check(False)

    def test_utf8_pool(self):
        self.check(True)

    def test_no_uses_sdk_and_alias(self):
        launcher = ("intent-filter", {}, [("action", {"android:name": "android.intent.action.MAIN"}, []),
                                          ("category", {"android:name": "android.intent.category.LAUNCHER"}, [])])
        tree = ("manifest", {"package": "org.x"}, [("application", {}, [
            ("activity", {"android:name": "org.x.Real"}, []),
            ("activity-alias", {"android:name": ".Alias", "android:targetActivity": "Real"}, [launcher])])])
        info = rp.manifest_info(rp.parse_axml(build_axml(tree)))
        self.assertEqual((info["min_sdk"], info["target_sdk"]), (1, 1))
        self.assertEqual(info["launcher"], "org.x.Real")

    def test_not_axml(self):
        with self.assertRaises(ValueError):
            rp.parse_axml(b"<manifest/>")


class ApkTests(unittest.TestCase):
    def apk(self, extra=None):
        entries = {
            "AndroidManifest.xml": build_axml(manifest_tree()),
            "classes.dex": build_dex([], refs=[(INSETS, "inset", "(IIII)" + INSETS)]),
            "classes2.dex": build_dex([], refs=[("Lcom/google/firebase/FirebaseApp;", "b", "()V"),
                                                (TEXTVIEW, "setAlpha", "(F)V")]),
            "res/drawable-v24/rose.png": b"x",
            "res/drawable-v24/both.png": b"x",
            "res/drawable-hdpi/both.png": b"x",
            "res/values-v26/styles.xml": b"x",
            "lib/armeabi-v7a/libgame.so": b"x",
        }
        entries.update(extra or {})
        return make_zip(entries)

    def test_full_analysis(self):
        atl = make_zip({"classes.dex": atl_dex()})
        r = rp.analyze(self.apk(), atl)
        self.assertEqual(r["dex_files"], ["classes.dex", "classes2.dex"])
        self.assertEqual(r["verdict"], "blocked")  # armeabi-v7a only
        self.assertEqual(r["native"], {"abis": ["armeabi-v7a"], "arm64": False})
        self.assertEqual(r["sdk"]["suggested_sdk_int"], 24)
        self.assertEqual(r["sdk"]["resources"], ["drawable/rose (v24)"])
        self.assertEqual(r["missing_atl_apis"]["total_methods"], 1)
        self.assertTrue(r["play_services"]["found"])
        self.assertEqual(r["try_it"], "android-translation-layer app.apk -l com/example/app/ui/Main --sdk-int 24")
        self.assertEqual(r["permissions"], ["android.permission.CAMERA", "android.permission.INTERNET"])
        json.dumps(r)  # JSON-ready
        text = rp.render_report(r)
        for section in ("Summary", "Try it", "Missing ATL APIs", "Play Services", "SDK level", "Permissions", "Native code"):
            self.assertIn("== %s ==" % section, text)
        self.assertIn("android.view.WindowInsets", text)

    def verdict(self, refs, extra=None):
        entries = {"AndroidManifest.xml": build_axml(manifest_tree()), "classes.dex": build_dex([], refs=refs)}
        entries.update(extra or {})
        return rp.analyze(make_zip(entries), make_zip({"classes.dex": atl_dex()}))

    def test_verdict_blocked(self):
        r = self.verdict([], {"lib/x86/libgame.so": b"x", "lib/armeabi-v7a/libgame.so": b"x"})
        self.assertEqual(r["verdict"], "blocked")

    def test_verdict_blocked_beats_play_services(self):
        r = self.verdict([("Lcom/google/firebase/FirebaseApp;", "b", "()V")], {"lib/x86/libgame.so": b"x"})
        self.assertEqual(r["verdict"], "blocked")

    def test_verdict_arm64_libs_are_fine(self):
        r = self.verdict([], {"lib/arm64-v8a/libgame.so": b"x", "lib/x86/libgame.so": b"x"})
        self.assertEqual(r["verdict"], "likely-works")

    def test_verdict_needs_work_for_play_services(self):
        r = self.verdict([("Lcom/google/android/gms/maps/MapView;", "a", "()V"), (INSETS, "inset", "(IIII)" + INSETS)])
        self.assertEqual(r["verdict"], "needs-work")  # also missing APIs, but Play Services decides

    def test_verdict_try_it_for_missing_apis(self):
        r = self.verdict([(INSETS, "inset", "(IIII)" + INSETS), (TEXTVIEW, "setNope", "()V")])
        self.assertEqual(r["verdict"], "try-it")
        self.assertEqual(r["reasons"], ["2 referenced android.* APIs are missing in ATL; the app crashes only if it "
                                        "reaches one, androidx guards many behind SDK checks"])

    def test_verdict_likely_works(self):
        r = self.verdict([(TEXTVIEW, "setAlpha", "(F)V")])
        self.assertEqual(r["verdict"], "likely-works")
        self.assertEqual(r["reasons"], [])

    def test_missing_atl_jar_does_not_crash(self):
        r = rp.analyze(self.apk(), "/nonexistent/api-impl.jar")
        self.assertFalse(r["missing_atl_apis"]["checked"])
        self.assertTrue(any("not found" in w for w in r["warnings"]))
        self.assertIn("not checked", rp.render_report(r))

    def test_sdk_not_suggested_when_resource_has_a_base_variant_or_is_not_above_min_sdk(self):
        r = rp.sdk_resources(["res/drawable-v24/a.png", "res/drawable/a.png", "res/drawable-v19/b.png"], 21)
        self.assertIsNone(r["suggested_sdk_int"])

    def test_sdk_suggestion_is_the_highest_of_the_lowest_variants(self):
        r = rp.sdk_resources(["res/drawable-v24/a.png", "res/drawable-v26/a.png", "res/layout-v30/b.xml"], 21)
        self.assertEqual(r["suggested_sdk_int"], 30)

    def test_sdk_flower_finder_gets_24_and_library_resources_are_ignored(self):
        names = ["res/drawable-v24/rose.png", "res/drawable-v24/poppy.png", "res/color-v31/m3_dynamic_dark_primary.xml",
                 "res/drawable-v23/abc_control_background.xml", "res/drawable-v26/notification_bg.xml",
                 "res/drawable-v26/btn_radio_to_on_mtrl_000.xml", "res/layout-v30/exo_player_view.xml"]
        r = rp.sdk_resources(names, 21)
        self.assertEqual(r["suggested_sdk_int"], 24)
        self.assertEqual(r["resources"], ["drawable/poppy (v24)", "drawable/rose (v24)"])
        self.assertEqual(len(r["library_resources"]), 5)
        self.assertIn("color/m3_dynamic_dark_primary (v31)", r["library_resources"])

    def test_sdk_compose_demo_gets_no_suggestion(self):
        names = ["res/color-v31/m3_dynamic_dark_default_color_primary_text.xml", "res/color-v31/m3_ref_palette_x.xml",
                 "res/drawable-v21/abc_ratingbar_material.xml", "res/color-v23/mtrl_btn_text_color_selector.xml",
                 "res/layout-v26/design_bottom_navigation_item.xml", "res/drawable-v24/compat_foo.xml",
                 "res/drawable-v24/tooltip_frame.xml", "res/drawable-v24/androidx_x.xml",
                 "res/drawable-v24/btn_checkbox_to_on.xml", "res/drawable-v24/common_google_signin_btn.xml",
                 "res/drawable-v24/material_x.xml"]
        r = rp.sdk_resources(names, 21)
        self.assertIsNone(r["suggested_sdk_int"])
        self.assertEqual(r["resources"], [])
        self.assertEqual(len(r["library_resources"]), 10)  # the v21 one is not above minSdk 21
        apk = make_zip({"AndroidManifest.xml": build_axml(manifest_tree()), "classes.dex": build_dex([]),
                        **{n: b"x" for n in names}})
        result = rp.analyze(apk, None)
        self.assertNotIn("--sdk-int", result["try_it"])
        text = rp.render_report(result)
        self.assertIn("library resources", text)
        self.assertIn("lowest value that works", rp.render_report(rp.analyze(
            make_zip({"AndroidManifest.xml": build_axml(manifest_tree()), "classes.dex": build_dex([]),
                      "res/drawable-v24/rose.png": b"x"}), None)))


KA = {"language": "ka"}
XXXHDPI_PNG, MDPI_PNG = "res/mipmap-xxxhdpi/ic_launcher.png", "res/mipmap-mdpi/ic_launcher.png"


def sample_arsc(utf8=False):
    """string/ is type 1 (0x7f01eeee), mipmap/ is type 2 (0x7f02eeee)."""
    return build_arsc([
        ("string", [
            ("app_name", [(KA, ("string", "გამარჯობა")), (None, ("string", "Hello")),
                          ({"language": "de"}, ("string", "Hallo"))]),  # 0x7f010000
            ("only_translated", [(KA, ("string", "ka only")), ({"language": "de"}, ("string", "de only"))]),  # 1
            ("alias", [(None, ("ref", 0x7F010000))]),  # 2
            ("number", [(None, ("int", 5))]),  # 3
            ("styled", [(None, "complex")]),  # 4
            ("loop_a", [(None, ("ref", 0x7F010006))]),  # 5
            ("loop_b", [(None, ("ref", 0x7F010005))]),  # 6
        ]),
        ("mipmap", [
            ("ic_launcher", [({"density": 160}, ("file", MDPI_PNG)), ({"density": 640}, ("file", XXXHDPI_PNG)),
                             ({"density": 0xFFFE}, ("file", "res/mipmap-anydpi-v26/ic_launcher.xml")),
                             ({"density": 280}, ("file", "res/mipmap-280dpi/ic_launcher.png"))]),  # 0x7f020000
            ("ic_plain", [(None, ("file", "res/mipmap/ic_plain.png"))]),  # 1
            ("ic_alias", [(None, ("ref", 0x7F020000))]),  # 2
        ]),
    ], utf8=utf8)


class ArscTests(unittest.TestCase):
    def test_string_prefers_the_configuration_without_language(self):
        for utf8 in (False, True):
            arsc = sample_arsc(utf8)
            self.assertEqual(rp.resolve_string(arsc, 0x7F010000), "Hello", utf8)  # the ka config comes first in the table
            self.assertEqual(rp.resolve_string(arsc, 0x7F010002), "Hello", utf8)  # an alias is followed

    def test_string_without_a_default_takes_the_first_configuration(self):
        self.assertEqual(rp.resolve_string(sample_arsc(), 0x7F010001), "ka only")

    def test_non_ascii_string(self):
        arsc = build_arsc([("string", [("x", [(KA, ("string", "გამარჯობა"))])])])
        self.assertEqual(rp.resolve_string(arsc, 0x7F010000), "გამარჯობა")

    def test_file_resource_lists_every_configuration_with_its_density(self):
        expected = [{"path": MDPI_PNG, "density": "mdpi", "dpi": 160},
                    {"path": XXXHDPI_PNG, "density": "xxxhdpi", "dpi": 640},
                    {"path": "res/mipmap-anydpi-v26/ic_launcher.xml", "density": "anydpi", "dpi": 0xFFFE},
                    {"path": "res/mipmap-280dpi/ic_launcher.png", "density": "280dpi", "dpi": 280}]
        arsc = sample_arsc()
        self.assertEqual(rp.resolve_files(arsc, 0x7F020000), expected)
        self.assertEqual(rp.resolve_files(arsc, 0x7F020002), expected)  # through an alias
        self.assertEqual(rp.resolve_files(arsc, 0x7F020001),
                         [{"path": "res/mipmap/ic_plain.png", "density": None, "dpi": 0}])
        self.assertEqual(rp.resolve_string(arsc, 0x7F020001), "res/mipmap/ic_plain.png")  # the file name is a string

    def test_unknown_and_complex_entries_give_none_or_empty(self):
        arsc = sample_arsc()
        for res_id in (0x7F010003,  # an integer, not a string
                       0x7F010004,  # complex
                       0x7F010005,  # a reference loop
                       0x7F0100FF,  # no such entry
                       0x7F030000,  # no such type
                       0x7F000000,  # type 0
                       0x01010000,  # another package
                       0, -1, "x", None):
            self.assertIsNone(rp.resolve_string(arsc, res_id), res_id)
        for res_id in (0x7F010003, 0x7F010004, 0x7F010005, 0x7F0200FF, 0x7F030000, 0x01020000, 0, -1, "x", None):
            self.assertEqual(rp.resolve_files(arsc, res_id), [], res_id)

    def test_malformed_tables_never_raise(self):
        arsc = sample_arsc()
        for bad in (b"", b"junk", None, b"\x02\x00\x0c\x00" + b"\xff" * 8, arsc[:12], arsc[:9]):
            self.assertIsNone(rp.resolve_string(bad, 0x7F010000))
            self.assertEqual(rp.resolve_files(bad, 0x7F020000), [])
        for n in range(0, len(arsc), 53):  # truncated anywhere
            rp.resolve_string(arsc[:n], 0x7F010000)
            rp.resolve_files(arsc[:n], 0x7F020000)

    def test_corrupted_bytes_never_raise(self):
        import random
        rng = random.Random(1234)
        arsc = sample_arsc()
        for _ in range(150):
            data = bytearray(arsc)
            for _ in range(4):
                data[rng.randrange(len(data))] = rng.randrange(256)
            rp.resolve_string(bytes(data), 0x7F010000)
            rp.resolve_files(bytes(data), 0x7F020000)


class SigningCertificateTests(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.gettempdir()) / ("revive-port-test-" + uuid.uuid4().hex)
        os.mkdir(str(self.tmp))  # plain mkdir: tempfile.mkdtemp can spin forever under a restrictive sandbox
        self.addCleanup(shutil.rmtree, str(self.tmp), True)

    def write(self, data, name="app.apk"):
        path = str(self.tmp / name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def certs(self, data):
        return rp.apk_signing_certificates(self.write(data))

    def test_the_certificate_is_the_sha256_of_the_der(self):
        self.assertEqual(sha(CERT_A), hashlib.sha256(CERT_A).hexdigest())
        self.assertNotEqual(sha(CERT_A), sha(CERT_B))
        self.assertEqual(self.certs(signed_apk({rp.SIG_BLOCK_V2: scheme_value([[CERT_A]])})), [sha(CERT_A)])

    def test_v2_block(self):
        data = signed_apk({0x42726577: b"padding pair", rp.SIG_BLOCK_V2: scheme_value([[CERT_A, CERT_B]], v3=False)})
        self.assertEqual(self.certs(data), [sha(CERT_A)])  # the first certificate of the signer
        with zipfile.ZipFile(io.BytesIO(data)) as z:  # the inserted block does not break the archive
            self.assertEqual(z.read("AndroidManifest.xml"), b"manifest")

    def test_v3_block(self):
        self.assertEqual(self.certs(signed_apk({rp.SIG_BLOCK_V3: scheme_value([[CERT_B]], v3=True)})), [sha(CERT_B)])

    def test_v3_wins_over_v2_and_v2_over_v1(self):
        both = {rp.SIG_BLOCK_V2: scheme_value([[CERT_A]]), rp.SIG_BLOCK_V3: scheme_value([[CERT_B]], v3=True)}
        self.assertEqual(self.certs(signed_apk(both)), [sha(CERT_B)])
        self.assertEqual(self.certs(signed_apk({rp.SIG_BLOCK_V2: scheme_value([[CERT_A]])},
                                               {"META-INF/CERT.RSA": pkcs7(CERT_B)})), [sha(CERT_A)])

    def test_one_hash_per_signer(self):
        value = scheme_value([[CERT_A], [CERT_B], [CERT_A]])
        self.assertEqual(self.certs(signed_apk({rp.SIG_BLOCK_V2: value})), [sha(CERT_A), sha(CERT_B)])

    def test_v1_signature_only(self):
        for name in ("META-INF/CERT.RSA", "META-INF/ANDROID.DSA", "META-INF/key.EC", "META-INF/cert.rsa"):
            self.assertEqual(self.certs(signed_apk({}, {name: pkcs7(CERT_A)})), [sha(CERT_A)], name)
        # a signing block without a v2/v3 scheme block (only padding) still falls back to the v1 signature
        self.assertEqual(self.certs(signed_apk({0x42726577: b"x" * 9}, {"META-INF/CERT.RSA": pkcs7(CERT_B)})),
                         [sha(CERT_B)])

    def test_unsigned_apk(self):
        self.assertEqual(self.certs(signed_apk({})), [])
        self.assertEqual(self.certs(signed_apk({}, {"META-INF/MANIFEST.MF": b"Manifest-Version: 1.0\r\n"})), [])
        self.assertEqual(self.certs(signed_apk({}, {"META-INF/services/x.RSA": pkcs7(CERT_A)})), [])  # not a signature

    def test_malformed_files_give_nothing_and_never_raise(self):
        self.assertEqual(rp.apk_signing_certificates(str(self.tmp / "missing.apk")), [])
        self.assertEqual(rp.apk_signing_certificates(str(self.tmp)), [])  # a folder
        for junk in (b"", b"PK\x05\x06", b"not an apk at all" * 100, b"\x00" * 5000, b"PK\x05\x06" + b"\xff" * 40):
            self.assertEqual(self.certs(junk), [])
        for name in ("META-INF/CERT.RSA", "META-INF/CERT.DSA"):
            for bad in (b"junk", b"\x30", b"\x30\x80\x00\x00", b"\x30\x05\x06", der(0x30, der(0x06, b"\x01")),
                        der(0x30, der(0x06, b"\x01") + der(0xA0, der(0x30, b""))),
                        der(0x30, der(0x06, b"\x01") + der(0xA0, der(0x30, der(0xA0, der(0x02, b"\x01")))))):
                self.assertEqual(self.certs(signed_apk({}, {name: bad})), [], (name, bad))

    def test_truncated_apks_give_nothing_and_never_raise(self):
        for data in (signed_apk({rp.SIG_BLOCK_V2: scheme_value([[CERT_A]])}),
                     signed_apk({}, {"META-INF/CERT.RSA": pkcs7(CERT_A)})):
            self.assertEqual(len(self.certs(data)), 1)
            path = self.write(b"")
            for n in range(0, len(data) - 1):
                with open(path, "wb") as f:
                    f.write(data[:n])
                self.assertEqual(rp.apk_signing_certificates(path), [], n)  # no central directory: unreadable

    def test_inconsistent_lengths_give_nothing(self):
        good = scheme_value([[CERT_A]])
        short_certificate = lp(CERT_A)[:-3]  # its length prefix claims more than is there
        cases = [
            good[:-1], good[:6],  # the declared lengths no longer fit
            struct.pack("<I", 0xFFFFFFFF) + good[4:],  # a signers length beyond the value
            struct.pack("<I", len(good) - 4) + struct.pack("<I", 0x7FFFFFFF) + good[8:],  # a signer beyond its list
            scheme_value([[]]),  # a signer with no certificate
            lp(lp(lp(lp(b"") + lp(short_certificate)) + lp(b"") + lp(b"key"))),  # a certificate beyond its list
            b"", b"\x00\x00\x00\x00", b"\xff" * 64,
        ]
        for value in cases:
            self.assertEqual(self.certs(signed_apk({rp.SIG_BLOCK_V2: value})), [], value[:12])
        data = signed_apk({rp.SIG_BLOCK_V2: good})
        cd = struct.unpack_from("<I", data, data.rfind(b"PK\x05\x06") + 16)[0]
        start = cd - len(good) - 44  # the block: size, one pair (length, id, value), size, magic
        mutations = {
            "leading size differs": (start, struct.pack("<Q", 5)),
            "trailing size too big": (cd - 24, struct.pack("<Q", 1 << 40)),
            "trailing size too small": (cd - 24, struct.pack("<Q", 8)),
            "pair length too big": (start + 8, struct.pack("<Q", 1 << 40)),
            "pair length too small": (start + 8, struct.pack("<Q", 2)),
        }
        for label, (at, raw) in mutations.items():
            broken = data[:at] + raw + data[at + len(raw):]
            self.assertEqual(self.certs(broken), [], label)

    def test_corrupted_bytes_never_raise(self):
        import random
        rng = random.Random(4321)
        for data in (signed_apk({rp.SIG_BLOCK_V3: scheme_value([[CERT_A]], v3=True)}),
                     signed_apk({}, {"META-INF/CERT.RSA": pkcs7(CERT_A)})):
            for _ in range(300):
                broken = bytearray(data)
                for _ in range(3):
                    broken[rng.randrange(len(broken))] = rng.randrange(256)
                self.assertIsInstance(self.certs(bytes(broken)), list)


if __name__ == "__main__":
    unittest.main()
