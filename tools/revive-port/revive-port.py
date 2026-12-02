#!/usr/bin/env python3
"""revive-port: tell an app developer what in an APK will not work under the Android Translation Layer (ATL).

    python3 revive-port.py app.apk [--atl PATH_TO_api-impl.jar] [--json]

Python 3 standard library only. The APK is only read as data (zip entries, dex and binary XML are parsed
here); no code from it is ever executed or loaded. Runs on the phone and on a PC.
See docs/ANDROID-APPS.md for what each report section means.
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import struct
import sys
import zipfile

DEFAULT_ATL = "/usr/lib/aarch64-linux-gnu/java/dex/android_translation_layer/api-impl.jar"
NO_INDEX = 0xFFFFFFFF
TOP_CLASSES = 30
# android.* packages that ART's core libraries provide, not ATL's api-impl.jar: not checked when ATL does not define them.
UNCHECKED_PREFIXES = ("Landroid/system/", "Landroid/icu/")
EXACT_CLASS_ONLY = ("<init>", "<clinit>")  # not inherited: only match on the exact class
# Resource name prefixes of well-known libraries (Material, AppCompat, ExoPlayer, ...): their -vNN resources are only
# used behind SDK checks, so they do not count for the --sdk-int suggestion.
LIBRARY_RESOURCE_PREFIXES = ("abc_", "m3_", "mtrl_", "material_", "design_", "notification_", "compat_", "tooltip_",
                             "androidx_", "btn_checkbox_", "btn_radio_", "exo_", "common_google_")
OBJECT_METHODS = {
    ("equals", "(Ljava/lang/Object;)Z"), ("hashCode", "()I"), ("toString", "()Ljava/lang/String;"),
    ("getClass", "()Ljava/lang/Class;"), ("notify", "()V"), ("notifyAll", "()V"), ("wait", "()V"),
    ("wait", "(J)V"), ("wait", "(JI)V"), ("clone", "()Ljava/lang/Object;"), ("finalize", "()V"),
}
SDK_SOURCE = "derived from res/ directory names (resources.arsc is not read); obfuscated resource paths hide this"


# ---------------------------------------------------------------- dex

def uleb(data, p):
    """Read an unsigned LEB128 at p; return (value, next position)."""
    result = shift = 0
    while True:
        b = data[p]
        p += 1
        result |= (b & 0x7F) << shift
        if b < 0x80:
            return result, p
        shift += 7


def parse_dex(data):
    """Parse one dex file into {"classes": {descriptor: {"super", "interfaces", "methods"}},
    "method_refs": [(class, name, signature)], "types": [descriptor]}.
    "methods" holds the (name, signature) pairs a class DEFINES (class_data direct + virtual lists)."""
    if data[:4] != b"dex\n":
        raise ValueError("not a dex file")
    (n_str, off_str, n_type, off_type, n_proto, off_proto, _n_field, _off_field,
     n_meth, off_meth, n_cls, off_cls) = struct.unpack_from("<12I", data, 0x38)
    strings = []
    for i in range(n_str):
        off = struct.unpack_from("<I", data, off_str + 4 * i)[0]
        _, p = uleb(data, off)  # utf16 length, not needed
        strings.append(data[p:data.index(b"\0", p)].decode("utf-8", "replace"))
    types = [strings[struct.unpack_from("<I", data, off_type + 4 * i)[0]] for i in range(n_type)]

    def type_list(off):  # u32 size, then u16 type indexes
        if not off:
            return []
        n = struct.unpack_from("<I", data, off)[0]
        return [types[t] for t in struct.unpack_from("<%dH" % n, data, off + 4)]

    protos = []
    for i in range(n_proto):
        _shorty, ret, params = struct.unpack_from("<III", data, off_proto + 12 * i)
        protos.append("(" + "".join(type_list(params)) + ")" + types[ret])
    method_refs = []
    for i in range(n_meth):
        cls, proto, name = struct.unpack_from("<HHI", data, off_meth + 8 * i)
        method_refs.append((types[cls], strings[name], protos[proto]))
    classes = {}
    for i in range(n_cls):
        cls, _flags, sup, ifaces, _src, _annot, class_data, _static = struct.unpack_from("<8I", data, off_cls + 32 * i)
        defined = set()
        if class_data:
            n_sfield, p = uleb(data, class_data)
            n_ifield, p = uleb(data, p)
            n_direct, p = uleb(data, p)
            n_virtual, p = uleb(data, p)
            for _ in range(2 * (n_sfield + n_ifield)):  # (field_idx_diff, access_flags) pairs
                _, p = uleb(data, p)
            for count in (n_direct, n_virtual):
                idx = 0  # method_idx_diff restarts at 0 for the virtual list
                for _ in range(count):
                    diff, p = uleb(data, p)
                    _, p = uleb(data, p)  # access_flags
                    _, p = uleb(data, p)  # code_off
                    idx += diff
                    defined.add(method_refs[idx][1:])
        classes[types[cls]] = {"super": types[sup] if sup != NO_INDEX else None,
                               "interfaces": type_list(ifaces), "methods": defined}
    return {"classes": classes, "method_refs": method_refs, "types": types}


def read_dex_files(z, warnings):
    """Parse and merge every classes*.dex (multi-dex) at the top of an open zip."""
    merged = {"classes": {}, "method_refs": [], "types": set(), "dex_files": []}
    for name in sorted(n for n in z.namelist() if re.fullmatch(r"classes\d*\.dex", n)):
        try:
            dex = parse_dex(z.read(name))
        except (ValueError, struct.error, IndexError) as e:
            warnings.append("cannot parse %s: %s" % (name, e))
            continue
        merged["classes"].update(dex["classes"])
        merged["method_refs"].extend(dex["method_refs"])
        merged["types"].update(dex["types"])
        merged["dex_files"].append(name)
    return merged


def load_atl(atl, warnings):
    """The classes ATL defines, or None (with a warning) when its api-impl.jar cannot be read."""
    if atl is None:
        return None
    if isinstance(atl, str) and not os.path.isfile(atl):
        warnings.append("ATL api-impl.jar not found at %s, pass --atl PATH_TO_api-impl.jar" % atl)
        return None
    try:
        with zipfile.ZipFile(atl) as z:
            classes = read_dex_files(z, warnings)["classes"]
    except (OSError, zipfile.BadZipFile) as e:
        warnings.append("cannot read ATL api-impl.jar: %s" % e)
        return None
    if not classes:
        warnings.append("ATL api-impl.jar has no classes*.dex")
        return None
    return classes


def lookup(atl_classes, cls, name, sig):
    """Is name+sig defined on cls or an ancestor (superclass and interfaces) in ATL?
    Constructors and static initializers are not inherited: <init> and <clinit> only match on cls itself.
    Returns "found", "missing", or "unverified" (the walk left ATL into java.* and we cannot see further)."""
    seen, todo, unverified = set(), [cls], False
    while todo:
        c = todo.pop()
        if c in seen:
            continue
        seen.add(c)
        d = atl_classes.get(c)
        if d is None:
            if c == "Ljava/lang/Object;":
                if (name, sig) in OBJECT_METHODS:
                    return "found"
            elif not c.startswith("Landroid/"):
                unverified = True
            continue
        if (name, sig) in d["methods"]:
            return "found"
        if name in EXACT_CLASS_ONLY:
            continue
        todo.extend(d["interfaces"])
        if d["super"]:
            todo.append(d["super"])
    return "unverified" if unverified else "missing"


def dotted(descriptor):
    return descriptor.lstrip("[")[1:-1].replace("/", ".")


def check_ref(app_classes, atl_classes, cls, name, sig):
    """Check one method reference. Returns (result, owner): result is "found", "missing", "unverified" or
    "not_checked"; owner is the android.* class a miss is reported under.
    A class ATL provides is looked up in ATL. A class the app defines is walked through the app's own hierarchy
    first (its super and interfaces, and the methods they define); if no app class defines the method, the lookup
    continues at the first non-app ancestors, so MainActivity->setContentView(I)V is checked as Activity's."""
    if cls not in app_classes:
        if cls not in atl_classes and cls.startswith(UNCHECKED_PREFIXES):
            return "not_checked", cls
        return lookup(atl_classes, cls, name, sig), cls
    if name in EXACT_CLASS_ONLY:  # constructors are not inherited; the app's own class defines its own
        return "found", cls
    seen, todo, ancestors = set(), [cls], []  # breadth first: the superclass before interfaces
    while todo:
        c = todo.pop(0)
        if c in seen:
            continue
        seen.add(c)
        d = app_classes.get(c)
        if d is None:
            ancestors.append(c)
            continue
        if (name, sig) in d["methods"]:
            return "found", cls
        todo.extend(([d["super"]] if d["super"] else []) + d["interfaces"])
    owner, unverified, unchecked = None, False, False
    for a in ancestors:
        if a not in atl_classes and a.startswith(UNCHECKED_PREFIXES):
            unchecked = True
            continue
        result = lookup(atl_classes, a, name, sig)
        if result == "found":
            return "found", cls
        if result == "unverified":
            unverified = True
        elif owner is None and a.startswith("Landroid/"):
            owner = a
    if unverified:
        return "unverified", cls
    if owner:
        return "missing", owner
    return ("not_checked" if unchecked else "found"), cls  # only java.lang.Object left: nothing to attribute


def find_missing(app, atl_classes):
    """android.* methods and classes the app references that ATL does not define, grouped by class.
    References through the app's own subclasses (MainActivity.setContentView) are checked too."""
    own = set(app["classes"])  # classes the app ships itself (androidx, android.support.*, ...) are not ATL's job
    per_class = {}  # class -> missing (name, sig) set; an empty set means only the type is referenced
    unverified = not_checked = 0
    for cls, name, sig in sorted(set(app["method_refs"])):
        if not cls.startswith("Landroid/") and cls not in own:
            continue
        result, owner = check_ref(app["classes"], atl_classes, cls, name, sig)
        if result == "missing":
            per_class.setdefault(owner, set()).add((name, sig))
        elif result == "unverified":
            unverified += 1
        elif result == "not_checked":
            not_checked += 1
    for t in app["types"]:
        t = t.lstrip("[")
        if t.startswith("Landroid/") and t not in own and t not in atl_classes and not t.startswith(UNCHECKED_PREFIXES):
            per_class.setdefault(t, set())
    classes = [{"class": dotted(c), "class_missing": c not in atl_classes, "count": len(ms) or 1,
                "methods": [n + s for n, s in sorted(ms)]} for c, ms in per_class.items()]
    classes.sort(key=lambda e: (-e["count"], e["class"]))
    return {"checked": True, "total_methods": sum(len(ms) for ms in per_class.values()),
            "total_classes": sum(1 for e in classes if e["class_missing"]),
            "unverified": unverified, "not_checked": not_checked, "classes": classes}


def find_play_services(app):
    types = sorted({dotted(t) for t in app["types"]
                    if re.match(r"\[*Lcom/google/(android/gms|firebase)/", t)})
    return {"found": bool(types), "type_count": len(types),
            "packages": sorted({t.rsplit(".", 1)[0] for t in types})}


# ---------------------------------------------------------------- binary XML (AndroidManifest.xml)

def _len8(data, p):
    b = data[p]
    return (((b & 0x7F) << 8) | data[p + 1], p + 2) if b & 0x80 else (b, p + 1)


def _len16(data, p):
    w = struct.unpack_from("<H", data, p)[0]
    if w & 0x8000:
        return ((w & 0x7FFF) << 16) | struct.unpack_from("<H", data, p + 2)[0], p + 4
    return w, p + 2


def parse_string_pool(data, pos):
    """RES_STRING_POOL_TYPE chunk at pos -> list of str (UTF-8 or UTF-16, per flag 0x100)."""
    header_size = struct.unpack_from("<H", data, pos + 2)[0]
    count, _styles, flags, strings_start = struct.unpack_from("<IIII", data, pos + 8)
    out = []
    for off in struct.unpack_from("<%dI" % count, data, pos + header_size):
        p = pos + strings_start + off
        if flags & 0x100:
            _, p = _len8(data, p)  # length in characters
            n, p = _len8(data, p)  # length in bytes
            out.append(data[p:p + n].decode("utf-8", "replace"))
        else:
            n, p = _len16(data, p)
            out.append(data[p:p + 2 * n].decode("utf-16-le", "replace"))
    return out


def _attr_value(strings, raw, dtype, value):
    if raw != -1:
        return strings[raw]
    if dtype == 0x03:  # TYPE_STRING
        return strings[value]
    if dtype == 0x10:  # TYPE_INT_DEC
        return value - (1 << 32) if value >= 1 << 31 else value
    if dtype == 0x12:  # TYPE_INT_BOOLEAN
        return value != 0
    if dtype == 0x01:  # TYPE_REFERENCE
        return "@0x%08x" % value
    return value


def parse_axml(data):
    """Android binary XML -> element tree {"tag", "attrs": {name: value}, "children": [...]} (namespaces dropped)."""
    if len(data) < 8 or struct.unpack_from("<H", data, 0)[0] != 0x0003:  # RES_XML_TYPE
        raise ValueError("not binary XML")
    pos = struct.unpack_from("<H", data, 2)[0]
    end = min(len(data), struct.unpack_from("<I", data, 4)[0])
    strings, root, stack = [], None, []
    while pos + 8 <= end:
        ctype, _hsize, size = struct.unpack_from("<HHI", data, pos)
        if size < 8:
            raise ValueError("bad chunk size")
        if ctype == 0x0001:  # RES_STRING_POOL_TYPE
            strings = parse_string_pool(data, pos)
        elif ctype == 0x0102:  # RES_XML_START_ELEMENT_TYPE
            _ns, name, attr_start, attr_size, attr_count = struct.unpack_from("<iiHHH", data, pos + 16)
            attrs = {}
            for i in range(attr_count):
                _ans, aname, raw, _sz, _res0, dtype, value = struct.unpack_from(
                    "<iiiHBBI", data, pos + 16 + attr_start + i * attr_size)
                attrs[strings[aname]] = _attr_value(strings, raw, dtype, value)
            node = {"tag": strings[name], "attrs": attrs, "children": []}
            if stack:
                stack[-1]["children"].append(node)
            else:
                root = node
            stack.append(node)
        elif ctype == 0x0103 and stack:  # RES_XML_END_ELEMENT_TYPE
            stack.pop()
        pos += size
    if root is None:
        raise ValueError("no root element")
    return root


def to_int(value, default):
    try:
        return int(value)
    except (TypeError, ValueError):
        return default


def full_class(package, name):
    """Manifest class names: '.Foo' and bare 'Foo' are relative to the package."""
    if name.startswith("."):
        return package + name if package else name[1:]
    if "." not in name and package:
        return package + "." + name
    return name


def manifest_info(root):
    """package, minSdk, targetSdk, launcher activities and permissions from the parsed manifest."""
    package = str(root["attrs"].get("package", ""))
    sdk = next((c["attrs"] for c in root["children"] if c["tag"] == "uses-sdk"), {})
    min_sdk = to_int(sdk.get("minSdkVersion"), 1)  # no uses-sdk: Android's default is 1
    target_sdk = to_int(sdk.get("targetSdkVersion"), min_sdk)
    permissions = sorted({str(c["attrs"]["name"]) for c in root["children"]
                          if c["tag"].startswith("uses-permission") and "name" in c["attrs"]})
    launchers = []
    application = next((c for c in root["children"] if c["tag"] == "application"), {"children": []})
    for comp in application["children"]:
        if comp["tag"] not in ("activity", "activity-alias"):
            continue
        for f in comp["children"]:
            if f["tag"] != "intent-filter":
                continue
            actions = {c["attrs"].get("name") for c in f["children"] if c["tag"] == "action"}
            categories = {c["attrs"].get("name") for c in f["children"] if c["tag"] == "category"}
            if "android.intent.action.MAIN" in actions and "android.intent.category.LAUNCHER" in categories:
                name = comp["attrs"].get("targetActivity") or comp["attrs"].get("name")  # an alias starts its target
                if name:
                    cls = full_class(package, str(name))
                    if cls not in launchers:
                        launchers.append(cls)
    return {"package": package, "min_sdk": min_sdk, "target_sdk": target_sdk,
            "launcher": launchers[0] if launchers else None, "launchers": launchers, "permissions": permissions}


# ---------------------------------------------------------------- resources.arsc (strings and files by resource id)

ARSC_MAX_REFS = 8  # how many @references are followed before giving up (a loop must not hang)
DENSITIES = {120: "ldpi", 160: "mdpi", 213: "tvdpi", 240: "hdpi", 320: "xhdpi", 480: "xxhdpi", 640: "xxxhdpi",
             0xFFFE: "anydpi", 0xFFFF: "nodpi"}


def _arsc_chunks(data, start, end):
    """(type, header size, position, size) of each chunk in data[start:end]; stops at the first malformed one."""
    pos, end = start, min(end, len(data))
    while pos + 8 <= end:
        ctype, hsize, size = struct.unpack_from("<HHI", data, pos)
        if size < 8 or hsize < 8 or hsize > size or pos + size > end:
            return
        yield ctype, hsize, pos, size
        pos += size


def _arsc_config(data, pos, room):
    """(language, country, density) of the ResTable_config at pos (`room` bytes are left in the chunk header);
    ("", "", 0) when the config is too short to say."""
    if room < 16:
        return "", "", 0
    size = struct.unpack_from("<I", data, pos)[0]
    if size < 16:
        return "", "", 0
    language = data[pos + 8:pos + 10].rstrip(b"\0").decode("latin-1")
    country = data[pos + 10:pos + 12].rstrip(b"\0").decode("latin-1")
    return language, country, struct.unpack_from("<H", data, pos + 14)[0]


def _arsc_table(data):
    """(global strings, {package id: (header size, position, size)}) of a resources.arsc."""
    if len(data) < 12 or struct.unpack_from("<H", data, 0)[0] != 0x0002:  # RES_TABLE_TYPE
        raise ValueError("not a resource table")
    hsize, size = struct.unpack_from("<HI", data, 2)
    strings, packages = None, {}
    for ctype, hs, pos, sz in _arsc_chunks(data, hsize, min(size, len(data))):
        if ctype == 0x0001 and strings is None:  # RES_STRING_POOL_TYPE: the global pool comes first
            strings = parse_string_pool(data, pos)
        elif ctype == 0x0200:  # RES_TABLE_PACKAGE_TYPE
            packages.setdefault(struct.unpack_from("<I", data, pos + 8)[0], (hs, pos, sz))
    return strings or [], packages


def _arsc_entries(data, table, res_id):
    """[(config, data type, value)] for res_id, one per configuration that defines it as a simple value.
    Complex (bag) and compact entries are left out. res_id is 0xPPTTEEEE: package, type, entry."""
    package, type_id, entry = res_id >> 24, (res_id >> 16) & 0xFF, res_id & 0xFFFF
    if package not in table[1] or type_id == 0:
        return []
    hsize, ppos, psize = table[1][package]
    found = []
    for ctype, chs, pos, size in _arsc_chunks(data, ppos + hsize, ppos + psize):
        if ctype != 0x0201:  # RES_TABLE_TYPE_TYPE: the entries of one type in one configuration
            continue
        tid, flags, _res, count, entries_start = struct.unpack_from("<BBHII", data, pos + 8)
        if tid != type_id:
            continue
        count = min(count, (size - chs) // 4)  # the offset table must fit in the chunk
        table_pos = pos + chs
        if flags & 0x01:  # sparse: (u16 entry index, u16 offset / 4) pairs
            offsets = [4 * o for i, o in (struct.unpack_from("<HH", data, table_pos + 4 * n) for n in range(count))
                       if i == entry]
            offset = offsets[0] if offsets else None
        elif entry >= count:
            offset = None
        elif flags & 0x02:  # 16-bit offsets / 4
            offset = struct.unpack_from("<H", data, table_pos + 2 * entry)[0]
            offset = None if offset == 0xFFFF else 4 * offset
        else:
            offset = struct.unpack_from("<I", data, table_pos + 4 * entry)[0]
            offset = None if offset == NO_INDEX else offset
        start = pos + entries_start + offset if offset is not None else None
        if start is None or start + 16 > pos + size:
            continue
        _esize, eflags = struct.unpack_from("<HH", data, start)
        if eflags & 0x0001 or eflags & 0x0008:  # FLAG_COMPLEX (a bag: style, array, plurals) / FLAG_COMPACT
            continue
        _vsize, _res0, dtype, value = struct.unpack_from("<HBBI", data, start + 8)
        found.append((_arsc_config(data, pos + 20, chs - 20), dtype, value))
    return found


def _arsc_string(data, table, res_id, depth):
    # the configuration without a language and region first (stable: the first one among equals)
    for config, dtype, value in sorted(_arsc_entries(data, table, res_id), key=lambda e: bool(e[0][0] or e[0][1])):
        if dtype == 0x03 and value < len(table[0]):  # TYPE_STRING
            return table[0][value]
        if dtype == 0x01 and depth > 0:  # TYPE_REFERENCE: an alias of another resource
            found = _arsc_string(data, table, value, depth - 1)
            if found is not None:
                return found
    return None


def _arsc_files(data, table, res_id, depth):
    files = []
    for (_language, _country, dpi), dtype, value in _arsc_entries(data, table, res_id):
        if dtype == 0x03 and value < len(table[0]):
            files.append({"path": table[0][value], "dpi": dpi,
                          "density": DENSITIES.get(dpi) or ("%ddpi" % dpi if dpi else None)})
        elif dtype == 0x01 and depth > 0:
            files += _arsc_files(data, table, value, depth - 1)
    return files


def resolve_string(arsc_bytes, res_id):
    """The string value of resource res_id (0x7f0a0001) in a resources.arsc, for the default configuration (no
    language or region; else the first one). A reference to another resource is followed. None when the id is
    unknown, the entry is complex or not a string, or the table is malformed: this never raises."""
    try:
        return _arsc_string(arsc_bytes, _arsc_table(arsc_bytes), res_id, ARSC_MAX_REFS)
    except Exception:  # untrusted bytes: whatever goes wrong inside the parser means "not found"
        return None


def resolve_files(arsc_bytes, res_id):
    """The file resources (drawable, mipmap, layout, ...) behind res_id: [{"path": "res/mipmap-hdpi/ic.png",
    "density": "hdpi" or None, "dpi": 240}], one per configuration, in table order. density is ldpi, mdpi, tvdpi,
    hdpi, xhdpi, xxhdpi, xxxhdpi, anydpi, nodpi, "<N>dpi" for another value, None when the configuration has none.
    [] when the id is unknown or the table is malformed: this never raises."""
    try:
        return _arsc_files(arsc_bytes, _arsc_table(arsc_bytes), res_id, ARSC_MAX_REFS)
    except Exception:  # untrusted bytes: whatever goes wrong inside the parser means "not found"
        return []


# ---------------------------------------------------------------- APK signing certificates

SIG_BLOCK_MAGIC = b"APK Sig Block 42"
SIG_BLOCK_V2, SIG_BLOCK_V3 = 0x7109871A, 0xF05368C0  # IDs of the scheme blocks inside the APK Signing Block
SIG_BLOCK_MAX = 16 << 20  # the largest signing block read; real ones are a few KiB
V1_SIGNATURE = re.compile(r"META-INF/[^/]+\.(?:RSA|DSA|EC)$", re.IGNORECASE)
V1_SIGNATURE_MAX = 1 << 20


def _length_prefixed(data, p, end):
    """(start, stop) of the field at p that starts with a little-endian u32 length; ValueError if it does not fit
    before `end`."""
    if p < 0 or end > len(data) or p + 4 > end:
        raise ValueError("truncated length")
    n = struct.unpack_from("<I", data, p)[0]
    if n > end - p - 4:
        raise ValueError("length beyond the enclosing field")
    return p + 4, p + 4 + n


def _end_of_central_directory(f, size):
    """The central directory offset named by the End of Central Directory record, or None when the file has no
    readable one. Follows the ZIP64 locator when the 32-bit offset is 0xFFFFFFFF."""
    tail_len = min(size, 22 + 0xFFFF)
    f.seek(size - tail_len)
    tail = f.read(tail_len)
    pos = tail.rfind(b"PK\x05\x06")
    while pos >= 0:
        if pos + 22 <= len(tail) and pos + 22 + struct.unpack_from("<H", tail, pos + 20)[0] <= len(tail):
            break
        pos = tail.rfind(b"PK\x05\x06", 0, pos + 3)
    if pos < 0:
        return None
    offset = struct.unpack_from("<I", tail, pos + 16)[0]
    if offset == 0xFFFFFFFF:  # ZIP64: the locator sits right before the EOCD and names the ZIP64 record
        if pos < 20 or tail[pos - 20:pos - 16] != b"PK\x06\x07":
            return None
        record_at = struct.unpack_from("<Q", tail, pos - 12)[0]
        if record_at > size - 56:
            return None
        f.seek(record_at)
        record = f.read(56)
        if len(record) != 56 or record[:4] != b"PK\x06\x06":
            return None
        offset = struct.unpack_from("<Q", record, 48)[0]
    return offset


def _signing_block_pairs(f, size):
    """{id: value} of the APK Signing Block that ends at the central directory, or None when the APK has none.
    ValueError when a block is there but its sizes do not add up."""
    offset = _end_of_central_directory(f, size)
    if offset is None or offset < 32 or offset > size:
        return None
    f.seek(offset - 24)
    footer = f.read(24)
    if len(footer) != 24 or footer[8:] != SIG_BLOCK_MAGIC:
        return None
    block_size = struct.unpack_from("<Q", footer, 0)[0]  # excludes its own 8 bytes, includes the 24-byte footer
    if block_size < 24 or block_size > SIG_BLOCK_MAX or block_size + 8 > offset:
        raise ValueError("bad signing block size")
    f.seek(offset - block_size - 8)
    block = f.read(block_size + 8)
    if len(block) != block_size + 8 or struct.unpack_from("<Q", block, 0)[0] != block_size:
        raise ValueError("the two signing block sizes differ")
    pairs, p, end = {}, 8, len(block) - 24
    while p < end:
        if p + 12 > end:
            raise ValueError("truncated pair")
        n = struct.unpack_from("<Q", block, p)[0]  # the length of id + value
        if n < 4 or n > end - p - 8:
            raise ValueError("bad pair length")
        pairs.setdefault(struct.unpack_from("<I", block, p + 8)[0], block[p + 12:p + 8 + n])
        p += 8 + n
    return pairs


def _scheme_certificates(value):
    """The first certificate (DER) of every signer of a v2 or v3 scheme block: signers -> signer -> signed data ->
    digests, certificates -> certificate. ValueError when a length does not fit."""
    certificates = []
    p, end = _length_prefixed(value, 0, len(value))
    while p < end:
        signer, p = _length_prefixed(value, p, end)
        data_start, data_end = _length_prefixed(value, signer, p)  # signed data: the first field of a signer
        _, digests_end = _length_prefixed(value, data_start, data_end)
        certs_start, certs_end = _length_prefixed(value, digests_end, data_end)
        first_start, first_end = _length_prefixed(value, certs_start, certs_end)
        certificates.append(bytes(value[first_start:first_end]))
    return certificates


def _der(data, p, end):
    """(tag, content start, content end) of the DER element at p; ValueError when it does not fit before `end`."""
    if p < 0 or end > len(data) or p + 2 > end:
        raise ValueError("truncated element")
    tag, n = data[p], data[p + 1]
    p += 2
    if tag & 0x1F == 0x1F:
        raise ValueError("high tag numbers are not used here")
    if n & 0x80:
        count = n & 0x7F
        if count == 0 or count > 4 or p + count > end:
            raise ValueError("unsupported length")  # also the BER indefinite form
        n = int.from_bytes(data[p:p + count], "big")
        p += count
    if n > end - p:
        raise ValueError("element beyond the enclosing one")
    return tag, p, p + n


def _pkcs7_first_certificate(data):
    """The first certificate (DER) in the certificates [0] field of a PKCS#7 SignedData, by a minimal DER walk:
    ContentInfo { OID, [0] { SignedData { version, digestAlgorithms, contentInfo, [0] certificates ... } } }."""
    tag, p, end = _der(data, 0, len(data))
    if tag != 0x30:
        raise ValueError("not a ContentInfo")
    tag, _, q = _der(data, p, end)  # the content type OID
    if tag != 0x06:
        raise ValueError("no content type")
    tag, p, end = _der(data, q, end)
    if tag != 0xA0:
        raise ValueError("no content")
    tag, p, end = _der(data, p, end)
    if tag != 0x30:
        raise ValueError("not a SignedData")
    while p < end:
        tag, start, stop = _der(data, p, end)
        if tag == 0xA0:  # certificates [0] IMPLICIT: the first element is the signer's certificate
            cert_tag, _, cert_end = _der(data, start, stop)
            if cert_tag != 0x30:
                raise ValueError("not a certificate")
            return bytes(data[start:cert_end])
        p = stop
    raise ValueError("no certificates")


def _v1_certificates(path):
    """One certificate (DER) per META-INF/*.RSA|*.DSA|*.EC signature file of the APK."""
    certificates = []
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            if V1_SIGNATURE.match(info.filename) and 0 < info.file_size <= V1_SIGNATURE_MAX:
                try:
                    certificates.append(_pkcs7_first_certificate(z.read(info)))
                except ValueError:
                    continue
    return certificates


def _certificates_of(path):
    with open(path, "rb") as f:
        f.seek(0, 2)
        pairs = _signing_block_pairs(f, f.tell())
    for scheme in (SIG_BLOCK_V3, SIG_BLOCK_V2):
        if pairs and scheme in pairs:
            return _scheme_certificates(pairs[scheme])
    return _v1_certificates(path)  # no signing block, or one without a v2/v3 scheme block


def apk_signing_certificates(path):
    """The lowercase sha256 hex of the signing certificate (DER) of every signer of the APK: the v3 block, else the
    v2 block, else the v1 (JAR) signature. [] when the APK is unsigned or cannot be read; this never raises."""
    try:
        hashes = []
        for certificate in _certificates_of(path):
            digest = hashlib.sha256(certificate).hexdigest()
            if digest not in hashes:
                hashes.append(digest)
        return hashes
    except Exception:  # untrusted bytes: whatever goes wrong while reading them means "no certificate"
        return []


# ---------------------------------------------------------------- resources, native code, verdict

def sdk_resources(names, min_sdk):
    """Resources whose every variant sits under a version qualifier (-vNN, always the last one) above minSdk.
    ATL sets SDK_INT to minSdk, so such a resource is not found; suggest the highest of their lowest versions.
    Resources of well-known libraries (m3_*, abc_*, ...) are listed apart and not used for the suggestion: they are
    only used behind SDK checks, and a higher SDK_INT makes androidx take newer code paths that ATL may lack."""
    variants = {}  # (type, resource) -> version per directory holding it (None: no version qualifier)
    for n in names:
        m = re.fullmatch(r"res/([^/]+)/([^/]+)", n)
        if not m:
            continue
        rtype, *qualifiers = m.group(1).split("-")
        if rtype == "values":  # many resources per file: the file name says nothing
            continue
        version = None
        if qualifiers and re.fullmatch(r"v\d+", qualifiers[-1]):
            version = int(qualifiers[-1][1:])
        variants.setdefault((rtype, m.group(2).split(".")[0]), []).append(version)
    above = {k: min(v) for k, v in variants.items() if None not in v and min(v) > min_sdk}
    only = {k: v for k, v in above.items() if not k[1].startswith(LIBRARY_RESOURCE_PREFIXES)}
    library = {k: v for k, v in above.items() if k not in only}
    return {"min_sdk": min_sdk, "suggested_sdk_int": max(only.values()) if only else None,
            "source": SDK_SOURCE,
            "resources": ["%s/%s (v%d)" % (k[0], k[1], v) for k, v in sorted(only.items())],
            "library_resources": ["%s/%s (v%d)" % (k[0], k[1], v) for k, v in sorted(library.items())]}


def native_libs(names):
    abis = sorted({m.group(1) for n in names for m in [re.match(r"lib/([^/]+)/[^/]+\.so$", n)] if m})
    return {"abis": abis, "arm64": "arm64-v8a" in abis}


def analyze(apk, atl=None):
    """Everything revive-port reports, as a JSON-ready dict. apk and atl are paths or file objects."""
    warnings = []
    with zipfile.ZipFile(apk) as z:
        names = z.namelist()
        app = read_dex_files(z, warnings)
        manifest = None
        if "AndroidManifest.xml" not in names:
            warnings.append("no AndroidManifest.xml in the APK")
        else:
            try:
                manifest = manifest_info(parse_axml(z.read("AndroidManifest.xml")))
            except (ValueError, struct.error, IndexError, KeyError) as e:
                warnings.append("cannot parse AndroidManifest.xml: %s" % e)
    if not app["dex_files"]:
        warnings.append("no classes*.dex found: nothing to check")
    atl_classes = load_atl(atl, warnings)
    missing = find_missing(app, atl_classes) if atl_classes else {"checked": False, "total_methods": 0,
                                                                  "total_classes": 0, "classes": []}
    play = find_play_services(app)
    min_sdk = manifest["min_sdk"] if manifest else 1
    sdk = sdk_resources(names, min_sdk)
    native = native_libs(names)

    reasons = []
    n_missing = sum(e["count"] for e in missing["classes"])
    blocked = bool(native["abis"]) and not native["arm64"]
    if blocked:
        reasons.append("native libraries for %s only, no arm64-v8a" % ", ".join(native["abis"]))
    if play["found"]:
        reasons.append("uses Google Play Services / Firebase, which revive does not have")
    if n_missing:
        reasons.append("%d referenced android.* APIs are missing in ATL; the app crashes only if it reaches one, "
                       "androidx guards many behind SDK checks" % n_missing)
    # Referenced is not called: missing APIs alone only mean "try it"; no arm64 libs or Play Services are real problems.
    verdict = "blocked" if blocked else "needs-work" if play["found"] else "try-it" if n_missing else "likely-works"
    if not missing["checked"]:
        reasons.append("API check skipped (ATL api-impl.jar not available)")

    display = apk if isinstance(apk, str) else "app.apk"
    command = "android-translation-layer " + shlex.quote(display)
    if manifest and manifest["launcher"]:
        command += " -l " + shlex.quote(manifest["launcher"].replace(".", "/"))
    if sdk["suggested_sdk_int"]:
        command += " --sdk-int %d" % sdk["suggested_sdk_int"]
    return {"apk": display, "verdict": verdict, "reasons": reasons, "manifest": manifest, "try_it": command,
            "dex_files": app["dex_files"], "missing_atl_apis": missing, "play_services": play, "sdk": sdk,
            "permissions": manifest["permissions"] if manifest else [], "native": native, "warnings": warnings}


# ---------------------------------------------------------------- report

def render_report(r):
    out = ["revive-port report for %s" % r["apk"], "", "== Summary ==", "Verdict: %s" % r["verdict"]]
    out += ["  - " + reason for reason in r["reasons"]]
    m = r["manifest"]
    if m:
        out.append("App: %s (minSdk %d, targetSdk %d), %d dex file(s)"
                   % (m["package"], m["min_sdk"], m["target_sdk"], len(r["dex_files"])))
    out += ["", "== Try it ==", r["try_it"]]
    if m and not m["launcher"]:
        out.append("(no MAIN/LAUNCHER activity found in the manifest: add -l pkg/path/Activity yourself)")
    out.append("(needs a Wayland display, a D-Bus session bus and XDG_RUNTIME_DIR, see docs/ANDROID-APPS.md)")
    miss = r["missing_atl_apis"]
    out += ["", "== Missing ATL APIs =="]
    if not miss["checked"]:
        out.append("not checked")
    else:
        out.append("%d methods and %d classes referenced by the app are not defined by ATL"
                   % (miss["total_methods"], miss["total_classes"]))
        for e in miss["classes"][:TOP_CLASSES]:
            out.append("  %s%s: %d" % (e["class"], " (class missing)" if e["class_missing"] else "", e["count"]))
            out += ["      " + s for s in e["methods"][:5]]
            if len(e["methods"]) > 5:
                out.append("      ... %d more" % (len(e["methods"]) - 5))
        if len(miss["classes"]) > TOP_CLASSES:
            out.append("  ... %d more classes (see --json)" % (len(miss["classes"]) - TOP_CLASSES))
        if miss["unverified"]:
            out.append("%d references could not be verified (inherited from java.* classes)" % miss["unverified"])
        if miss["not_checked"]:
            out.append("%d references to android.system.* / android.icu.* not checked (ART core libraries)"
                       % miss["not_checked"])
    play = r["play_services"]
    out += ["", "== Play Services =="]
    if play["found"]:
        out.append("FOUND: %d com.google.android.gms / com.google.firebase types; unavailable on revive" % play["type_count"])
        out += ["  " + p for p in play["packages"][:8]]
    else:
        out.append("none")
    sdk = r["sdk"]
    out += ["", "== SDK level =="]
    out.append("ATL sets SDK_INT to minSdk (%d) unless --sdk-int N is given" % sdk["min_sdk"])
    if sdk["suggested_sdk_int"]:
        out.append("app resources only available for a higher SDK level: suggest --sdk-int %d" % sdk["suggested_sdk_int"])
        out += ["  " + s for s in sdk["resources"][:10]]
        if len(sdk["resources"]) > 10:
            out.append("  ... %d more" % (len(sdk["resources"]) - 10))
        out.append("A higher --sdk-int can expose newer missing APIs (androidx takes newer code paths): "
                   "use the lowest value that works.")
    else:
        out.append("no app resource found that exists only above minSdk")
    if sdk["library_resources"]:
        out.append("%d library resources exist only above minSdk (usually guarded by SDK checks, not used for the "
                   "suggestion):" % len(sdk["library_resources"]))
        out += ["  " + s for s in sdk["library_resources"][:5]]
        if len(sdk["library_resources"]) > 5:
            out.append("  ... %d more (see --json)" % (len(sdk["library_resources"]) - 5))
    out.append("(%s)" % sdk["source"])
    out += ["", "== Permissions =="]
    out += ["  " + p for p in r["permissions"]] or ["none"]
    nat = r["native"]
    out += ["", "== Native code =="]
    if nat["abis"]:
        out.append("lib/ ABIs: %s; arm64-v8a %s" % (", ".join(nat["abis"]), "present" if nat["arm64"] else "MISSING"))
    else:
        out.append("no native libraries")
    if r["warnings"]:
        out += ["", "== Warnings =="] + ["  " + w for w in r["warnings"]]
    return "\n".join(out) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(prog="revive-port", description="Report what in an APK will not work under ATL.")
    ap.add_argument("apk")
    ap.add_argument("--atl", default=DEFAULT_ATL, metavar="PATH_TO_api-impl.jar",
                    help="ATL's api-impl.jar (default: %(default)s)")
    ap.add_argument("--json", action="store_true", help="print the report as JSON")
    args = ap.parse_args(argv)
    try:
        result = analyze(args.apk, args.atl)
    except (OSError, zipfile.BadZipFile) as e:
        print("revive-port: cannot read %s: %s" % (args.apk, e), file=sys.stderr)
        return 2
    sys.stdout.write(json.dumps(result, indent=2) + "\n" if args.json else render_report(result))
    return 0


if __name__ == "__main__":
    sys.exit(main())
