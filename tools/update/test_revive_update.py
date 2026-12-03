"""Tests for revive-update: no root, no btrfs, no sgdisk, no qbootctl and no network. Every command goes to a fake runner;
the files (revive/slots, the system subvolumes) are plain files in a temporary directory, and the partition table is a
synthetic GPT (built here, CRC32s and all) that the fake sgdisk edits.

    python tools/update/test_revive_update.py
"""
import contextlib
import hashlib
import importlib.machinery
import importlib.util
import io
import os
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import uuid
import zlib
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent


def _load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, str(path))
    spec = importlib.util.spec_from_loader(name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


ru = _load("revive_update", HERE / "revive_update.py")
MIB = ru.MIB
GIB = 1024 * MIB
DISK = "/dev/mmcblk0"
SUBDIRS = ("proc", "sys", "dev", "dev/pts", "run")  # what is bound into the snapshot, in this order

# The partition table of the Mi A2, as far as revive-update cares: 19 _a/_b pairs and the GUIDs the bootloader checks.
BOOT_GUID = "20117F86-E985-4357-B9EE-374BC1D8487D"
SYSTEM_GUID = "97D7B011-54DA-4835-B3C4-917AD6E73D74"
INACTIVE_GUID = "77036CD4-03D5-42BB-8ED1-37E5A88BAA34"
PAIRS = ("abl", "bluetooth", "boot", "cmnlib", "cmnlib64", "devcfg", "dsp", "dtbo", "hyp", "keymaster", "lksecapp",
         "mdtpsecapp", "modem", "pmic", "rpm", "system", "tz", "vbmeta", "vendor")
ROOT_DEVICE = "/dev/mmcblk0p%d" % (3 + 2 * len(PAIRS) + 1)  # userdata, the last entry of factory_table()


def part(name, guid, attributes, first, last):
    return {"name": name, "guid": guid, "attributes": attributes, "first": first, "last": last}


def real_guid(base):
    """The type GUID of <base>_<slot> while its slot is the active one."""
    if base == "boot":
        return BOOT_GUID
    if base == "system":
        return SYSTEM_GUID
    return str(uuid.uuid5(uuid.NAMESPACE_DNS, base + ".revive.test")).upper()


def factory_table(active="a"):
    """The entries of the partition table (a list of dicts, None for an empty entry) as the factory ROM leaves them with
    `active` the active slot: its partitions have their real type GUIDs and the active bit (boot_<active> also priority 3,
    retry count 7 and successful), every partition of the other slot has the inactive GUID (boot_<other> priority 2).
    Entry 3 is empty, so a partition number is not a place in a list of partitions."""
    table = [part("misc", "EF32A33B-A409-486C-9141-9FFB711F6266", 0, 40000, 41023),
             part("persist", "6C95E238-E343-4BA8-B489-8681ED22AD0B", 0, 50000, 59999),
             None]
    lba = 100000
    for slot in "ab":
        for base in PAIRS:
            size = 131072 if base == "boot" else 2048 * (1 + PAIRS.index(base))
            on = slot == active
            if base == "boot":
                attributes = 0x7F << 48 if on else 1 << 49
            else:
                attributes = 1 << 50 if on else 0
            table.append(part("%s_%s" % (base, slot), real_guid(base) if on else INACTIVE_GUID, attributes,
                              lba, lba + size - 1))
            lba += size
    table.append(part("userdata", "1B81E7E6-F50D-419B-A739-2AEEF8DA3335", 0, lba, lba + 999999))
    return table


def copy_table(table):
    return [dict(entry) if entry is not None else None for entry in table]


def find(table, name):
    return next(entry for entry in table if entry is not None and entry["name"] == name)


def number(table, name):
    """The partition number (the place in the entry array, counted from 1) of `name`."""
    return 1 + next(i for i, entry in enumerate(table) if entry is not None and entry["name"] == name)


def dev(table, name):
    return "%sp%d" % (DISK, number(table, name))


def gpt_image(table, sector=512, count=128, entry_size=128, this_lba=1):
    """The first sectors of a disk for `table`: a protective MBR sector, the GPT header and the entry array, laid out
    from the offsets of the UEFI spec and with both CRC32s right."""
    entries = bytearray(count * entry_size)
    for index, entry in enumerate(table):
        if entry is None:
            continue
        raw = bytearray(entry_size)
        raw[0:16] = uuid.UUID(entry["guid"]).bytes_le
        raw[16:32] = uuid.UUID(int=index + 1).bytes_le  # the unique GUID
        struct.pack_into("<Q", raw, 32, entry["first"])
        struct.pack_into("<Q", raw, 40, entry["last"])
        struct.pack_into("<Q", raw, 48, entry["attributes"])
        raw[56:128] = entry["name"].encode("utf-16-le").ljust(72, b"\0")
        entries[index * entry_size:(index + 1) * entry_size] = raw
    header = bytearray(92)
    header[0:8] = b"EFI PART"
    struct.pack_into("<I", header, 8, 0x00010000)  # revision 1.0
    struct.pack_into("<I", header, 12, 92)  # header size
    struct.pack_into("<Q", header, 24, this_lba)  # the LBA of this header
    struct.pack_into("<Q", header, 32, 7000000)  # the backup header
    struct.pack_into("<Q", header, 40, 34)  # first usable LBA
    struct.pack_into("<Q", header, 48, 6999966)  # last usable LBA
    header[56:72] = uuid.UUID(int=0xD15C).bytes_le  # the disk GUID
    struct.pack_into("<Q", header, 72, 2)  # the entry array starts at LBA 2
    struct.pack_into("<I", header, 80, count)
    struct.pack_into("<I", header, 84, entry_size)
    struct.pack_into("<I", header, 88, zlib.crc32(bytes(entries)) & 0xFFFFFFFF)
    struct.pack_into("<I", header, 16, zlib.crc32(bytes(header)) & 0xFFFFFFFF)  # computed with this field zero
    return bytes(sector) + bytes(header).ljust(sector, b"\0") + bytes(entries)


def apply_sgdisk(table, argv):
    """What sgdisk does to the entries of `table` (edited in place) for `argv`: its options in order, `-t N:GUID` and
    `-A N:set:BIT` / `-A N:clear:BIT`. ValueError for anything sgdisk would refuse."""
    assert argv[0] == "sgdisk" and argv[-1] == DISK, argv
    options = argv[1:-1]
    if len(options) % 2:
        raise ValueError("an option without a value")
    for flag, value in zip(options[0::2], options[1::2]):
        fields = value.split(":")
        entry = table[int(fields[0]) - 1]
        if entry is None:
            raise ValueError("no partition %s" % fields[0])
        if flag == "-t" and len(fields) == 2:
            entry["guid"] = str(uuid.UUID(fields[1])).upper()
        elif flag == "-A" and len(fields) == 3 and fields[1] in ("set", "clear") and 0 <= int(fields[2]) < 64:
            if fields[1] == "set":
                entry["attributes"] |= 1 << int(fields[2])
            else:
                entry["attributes"] &= ~(1 << int(fields[2]))
        else:
            raise ValueError("cannot make sense of %s %s" % (flag, value))


def expected_sgdisk(table, new):
    """The sgdisk command that ABL's set_active amounts to, written out from the rules (the test's own copy of them)."""
    old = "a" if new == "b" else "b"
    argv = ["sgdisk"]
    for base in PAIRS:  # the type GUIDs of every pair swap places
        a, b = number(table, base + "_a"), number(table, base + "_b")
        argv += ["-t", "%d:%s" % (a, find(table, base + "_b")["guid"]),
                 "-t", "%d:%s" % (b, find(table, base + "_a")["guid"])]
    n, o = number(table, "boot_" + new), number(table, "boot_" + old)
    for bit in (48, 49, 50, 51, 52, 53):  # boot_<new>: priority 3, active, retry count 7
        argv += ["-A", "%d:set:%d" % (n, bit)]
    for bit in (54, 55):  # not successful, bootable
        argv += ["-A", "%d:clear:%d" % (n, bit)]
    argv += ["-A", "%d:clear:50" % o, "-A", "%d:clear:48" % o, "-A", "%d:set:49" % o]  # boot_<old>: priority 2, inactive
    for index, entry in enumerate(table):  # the active bit of every other partition of the two slots
        if entry is None or index + 1 in (n, o):
            continue
        if entry["name"].endswith("_" + new):
            argv += ["-A", "%d:set:50" % (index + 1)]
        elif entry["name"].endswith("_" + old):
            argv += ["-A", "%d:clear:50" % (index + 1)]
    return argv + [DISK]


def switched_table(table, new):
    after = copy_table(table)
    apply_sgdisk(after, expected_sgdisk(table, new))
    return after


def mountinfo(system="root-1"):
    """/proc/self/mountinfo of a phone that booted `system` (None: a phone with an ext4 root)."""
    if system is None:
        return "29 1 8:2 / / rw,relatime shared:1 - ext4 /dev/sda2 rw\n"
    return ("29 1 0:26 /@revive/%(s)s / rw,relatime shared:1 - btrfs %(d)s "
            "rw,ssd,discard=async,space_cache=v2,subvolid=257,subvol=/@revive/%(s)s\n"
            "30 29 0:6 / /dev rw,nosuid shared:2 - devtmpfs dev rw,size=1948120k\n"
            "31 29 0:27 / /proc rw,nosuid,nodev,noexec,relatime shared:3 - proc proc rw\n") % {"s": system,
                                                                                               "d": ROOT_DEVICE}


def cmdline_text(slot="a"):
    return ("console=tty0 loglevel=5 panic=0 clk_ignore_unused androidboot.verifiedbootstate=orange "
            "androidboot.slot_suffix=_%s androidboot.serialno=0123456789 root=/dev/ram0\n" % slot)


def qbootctl_text(slot="a"):
    return ("Current slot: _%s\nSLOT _a:\n\tActive      : %d\n\tSuccessful  : 1\n\tBootable    : 1\n"
            "SLOT _b:\n\tActive      : %d\n\tSuccessful  : 0\n\tBootable    : 1\n" % (slot, slot == "a", slot == "b"))


class FakePhone:
    """The phone, as far as revive-update can tell. Calling it runs a command: the argv is recorded in `calls`, and the
    commands that change anything do it to the fake. A snapshot is a new directory (and a new subvolume) and a delete
    removes it, in a temporary directory (the top level of the filesystem); sgdisk edits `table` (see factory_table); dd
    copies what one partition holds onto another (`content` maps a device node to a token that stands for what it holds,
    and sha256sum hashes the token); the list of what is mounted shows a missing or an extra umount. Any command that a
    predicate in `fail` matches fails, with an exit status or by raising the exception it is given. `sgdisk_effect` makes
    sgdisk misbehave: "ignored" (says it worked, changes nothing), "garbled" (writes a table whose header CRC32 is wrong),
    "applied-but-fails" (writes the table and exits with status 4), "interrupted" (an interrupt, before it wrote anything)
    or "applied-then-interrupted" (it wrote the table, and then an interrupt came).

    `lstat` is os.lstat as the tool sees it: a temporary directory has no btrfs inode numbers, and a test cannot count on
    being able to make symbolic links, so the paths in `subvolumes` show as subvolume roots (directories with inode number
    256) and the paths in `links` as symbolic links; everything else is the real thing. `events` records the order of
    "sgdisk" and "read" (of the partition table) and, with FakeMask, of "block" and "unblock"."""

    def __init__(self, test, slot="a", slots="a=root-1\nb=root-1\n", systems=("root-1",), table=None):
        self.top = tempfile.mkdtemp(prefix="revive-top-")
        test.addCleanup(shutil.rmtree, self.top, True)
        self.subvolumes, self.links, self.events = set(), set(), []
        os.makedirs(os.path.join(self.top, "revive"))
        for name in systems:
            self.make_subvolume(os.path.join(self.top, "@revive", name))
        if slots is not None:
            self.write_slots(slots)
        self.slot = slot
        self.table = table if table is not None else factory_table(slot)
        self.content = {}
        for index, entry in enumerate(self.table):
            base, _, suffix = entry["name"].rpartition("_") if entry is not None else ("", "", "")
            if base in PAIRS and suffix in ("a", "b"):
                if base in ("boot", "system"):
                    token = "%s_%s" % (base, suffix)
                else:  # the same firmware in both slots (vendor too, as measured), but for two partitions that the other
                    #   slot has an older one of
                    token = "fw-" + base + ("-old" if suffix != slot and base in ("keymaster", "mdtpsecapp") else "")
                self.content["%sp%d" % (DISK, index + 1)] = token
        self.calls = []
        self.mounted = []
        self.fail = []
        self.boot_image = None  # bytes: the /boot/revive/boot.img that the upgrade leaves in the new system
        self.boot_image_links = ()  # parts of that path (relative to the system) that lstat shows as symbolic links
        self.partition_size = 64 * MIB
        self.sgdisk_effect = "applied"
        self.corrupt_copies = False  # dd of one partition onto another writes something else
        self.damaged_head = False  # the first sectors of the disk read back with a wrong header CRC32
        self.relocated = {}  # device node -> (disk, number), where sysfs says something else than the table does (or an
        #   exception: sysfs cannot place the device)

    @staticmethod
    def key(path):
        return os.path.normcase(os.path.normpath(path))

    def make_subvolume(self, path):
        os.makedirs(path)
        self.subvolumes.add(self.key(path))

    def lstat(self, path):
        key = self.key(path)
        if key in self.links:
            return os.stat_result((stat.S_IFLNK | 0o777, 1, 0, 1, 0, 0, 0, 0, 0, 0))
        if key in self.subvolumes:
            return os.stat_result((stat.S_IFDIR | 0o755, ru.BTRFS_SUBVOLUME_INO, 0, 1, 0, 0, 0, 0, 0, 0))
        fields = list(os.lstat(path))[:10]
        if fields[1] == ru.BTRFS_SUBVOLUME_INO:  # a real directory must never pass for a subvolume
            fields[1] += 1
        return os.stat_result(fields)

    def slots_path(self):
        return os.path.join(self.top, "revive", "slots")

    def write_slots(self, text):
        with open(self.slots_path(), "wb") as f:
            f.write(text.encode("utf-8"))

    def read_slots(self):
        with open(self.slots_path(), "rb") as f:
            return f.read()

    def disk_head(self):
        data = gpt_image(self.table)
        if self.damaged_head:
            data = data[:512 + 40] + bytes([data[512 + 40] ^ 1]) + data[512 + 41:]
        return data

    def digest(self, device):
        return hashlib.sha256(self.content[device].encode("utf-8")).hexdigest()

    def sgdisk(self, argv):
        self.events.append("sgdisk")
        table = copy_table(self.table)
        try:
            apply_sgdisk(table, argv)
        except (ValueError, IndexError) as e:
            return ru.Done(4, "sgdisk: %s\n" % e)
        done = ru.Done(0, "The operation has completed successfully.\n")
        if self.sgdisk_effect == "ignored":
            return done
        if self.sgdisk_effect == "interrupted":
            raise KeyboardInterrupt()
        self.table = table
        if self.sgdisk_effect == "garbled":
            self.damaged_head = True
        elif self.sgdisk_effect == "applied-but-fails":
            return ru.Done(4, "Warning: the table was written, and then something went wrong\n")
        elif self.sgdisk_effect == "applied-then-interrupted":
            raise KeyboardInterrupt()
        return done

    def __call__(self, argv, capture=False):
        self.calls.append(list(argv))
        for matches, outcome in self.fail:
            if matches(argv):
                if isinstance(outcome, BaseException):
                    raise outcome
                return ru.Done(outcome, "")
        if argv[0] == "mount" and "--make-private" not in argv:
            self.mounted.append(argv[-1])
        elif argv[0] == "umount":
            if argv[1] not in self.mounted:
                return ru.Done(32, "not mounted")
            self.mounted.remove(argv[1])
        elif argv[:3] == ["btrfs", "subvolume", "snapshot"]:
            self.make_subvolume(argv[4])
        elif argv[:3] == ["btrfs", "subvolume", "delete"]:
            shutil.rmtree(argv[3])
            self.subvolumes.discard(self.key(argv[3]))
        elif argv == ["qbootctl"]:
            return ru.Done(0, qbootctl_text(self.slot))
        elif argv[:2] == ["blockdev", "--getsize64"]:
            return ru.Done(0, "%d\n" % self.partition_size)
        elif argv[0] == "sha256sum":
            return ru.Done(0, "%s  %s\n" % (self.digest(argv[1]), argv[1]))
        elif argv[0] == "dd":
            args = dict(word.split("=", 1) for word in argv[1:])
            held = self.content.get(args["if"], "image:" + args["if"])
            copy = args["if"] in self.content
            self.content[args["of"]] = held + ":corrupt" if copy and self.corrupt_copies else held
        elif argv[0] == "sgdisk":
            return self.sgdisk(argv)
        elif argv[0] == "chroot" and argv[-1] == "full-upgrade" and self.boot_image is not None:
            directory = os.path.join(argv[1], "boot", "revive")
            os.makedirs(directory)
            with open(os.path.join(directory, "boot.img"), "wb") as f:
                f.write(self.boot_image)
            for relative in self.boot_image_links:
                self.links.add(self.key(os.path.join(argv[1], *relative.split("/"))))
        return ru.Done(0, "")


class FakeDisks:
    """ru.Disks over the fake phone: /dev/mmcblk0p<N> is entry N of its partition table."""

    def __init__(self, phone):
        self.phone = phone

    def resolve(self, label):
        for index, entry in enumerate(self.phone.table):
            if entry is not None and entry["name"] == label:
                return "%sp%d" % (DISK, index + 1)
        raise ru.UpdateError("cannot find the partition %s" % label)

    def locate(self, device):
        disk, _, n = device.rpartition("p")
        found = self.phone.relocated.get(device, (disk, int(n)))
        if isinstance(found, BaseException):  # sysfs cannot place this device
            raise found
        return found

    def read_head(self, disk, length):
        assert disk == DISK, disk
        self.phone.events.append("read")
        return self.phone.disk_head()[:length]

    def sector_size(self, disk):
        return 512


class FakeMask:
    """Stands in for ru.signals_blocked: a context manager that notes in `events` when the signals are held and when they
    are released, and that can deliver a held signal as it releases them (`deliver`: the exception that the signal's handler
    raises at that moment, e.g. a KeyboardInterrupt)."""

    def __init__(self, events, deliver=None):
        self.events, self.deliver = events, deliver
        self.held = False

    def __call__(self):
        return self

    def __enter__(self):
        self.held = True
        self.events.append("block")

    def __exit__(self, *exc):
        self.held = False
        self.events.append("unblock")
        if self.deliver is not None:
            raise self.deliver
        return False


class PhoneCase(unittest.TestCase):
    def phone(self, **kwargs):
        return FakePhone(self, **kwargs)

    def updater(self, phone, running="root-1", free=10 * GIB, cmdline=None, deliver=None):
        out, err = [], []
        self.mask = FakeMask(phone.events, deliver)
        updater = ru.Updater(runner=phone, out=out.append, err=err.append, read_mountinfo=lambda: mountinfo(running),
                             read_cmdline=lambda: cmdline_text(phone.slot) if cmdline is None else cmdline,
                             free_bytes=lambda path: free, make_temp=lambda: phone.top, disks=FakeDisks(phone),
                             lstat=phone.lstat, block_signals=self.mask)
        return updater, out, err

    def after(self, updater, matches, change):
        """Calls `change()` once a command that `matches` (a predicate on its argv) has run: the phone changing under the
        updater, between one of its checks and the next."""
        run = updater.runner

        def runner(argv, capture=False):
            done = run(argv, capture)
            if matches(argv):
                change()
            return done

        updater.runner = runner

    def at(self, phone, argv):
        self.assertIn(argv, phone.calls)
        return phone.calls.index(argv)

    def ran(self, phone, *prefix):
        return [call for call in phone.calls if call[:len(prefix)] == list(prefix)]


# ---------------------------------------------------------------- the slots file, names, pruning

class SlotsFileTests(unittest.TestCase):
    def test_parse_the_file_build_sh_writes(self):
        self.assertEqual(ru.parse_slots("a=root-1\nb=root-1\n"), {"a": "root-1", "b": "root-1"})

    def test_parse_reads_it_the_way_the_initramfs_does(self):
        # tr -d ' \r' on the value, the first line for a slot wins, any other line is ignored
        text = "# the systems\r\na=root- 3 \r\nb=root-4\r\nb=root-9\r\nc=root-7\r\n a=root-8\r\nnonsense\r\n"
        self.assertEqual(ru.parse_slots(text), {"a": "root-3", "b": "root-4"})

    def test_a_slot_without_a_usable_line_is_missing(self):
        self.assertEqual(ru.parse_slots(""), {})
        self.assertEqual(ru.parse_slots("a=\nb=root-2\n"), {"b": "root-2"})
        self.assertEqual(ru.parse_slots("a=\na=root-5\n"), {})  # the first line counts, empty or not

    def test_effective_slots_fill_in_what_the_initramfs_boots(self):
        self.assertEqual(ru.effective_slots({}), {"a": "root-1", "b": "root-1"})
        self.assertEqual(ru.effective_slots({"b": "root-4"}), {"a": "root-1", "b": "root-4"})

    def test_a_name_the_initramfs_refuses_is_refused(self):
        for text in ("a=.hidden\n", "a=root-1/x\n", "a=../root-1\n", "a=-rf\n", "b=root\t1\n", "b=root 1/2\n"):
            with self.assertRaises(ru.UpdateError, msg=text):
                ru.parse_slots(text)

    def test_format_and_parse_agree(self):
        text = ru.format_slots({"a": "root-3", "b": "root-4"})
        self.assertEqual(text, "a=root-3\nb=root-4\n")
        self.assertEqual(ru.parse_slots(text), {"a": "root-3", "b": "root-4"})

    def test_format_refuses_a_bad_name(self):
        with self.assertRaises(ru.UpdateError):
            ru.format_slots({"a": "root-3", "b": "../x"})
        with self.assertRaises(ru.UpdateError):
            ru.format_slots({"a": "root-3"})

    def test_the_other_slot(self):
        self.assertEqual(ru.other_slot("a"), "b")
        self.assertEqual(ru.other_slot("b"), "a")
        with self.assertRaises(ru.UpdateError):
            ru.other_slot("c")


class AtomicWriteTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="revive-atomic-")
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.path = os.path.join(self.dir, "slots")

    def read(self):
        with open(self.path, "rb") as f:
            return f.read()

    def test_replaces_the_file_and_leaves_nothing_behind(self):
        with open(self.path, "wb") as f:
            f.write(b"a=root-1\nb=root-1\n")
        ru.write_atomic(self.path, b"a=root-1\nb=root-2\n")
        self.assertEqual(self.read(), b"a=root-1\nb=root-2\n")
        self.assertEqual(os.listdir(self.dir), ["slots"])

    def test_creates_the_file_when_there_is_none(self):
        ru.write_atomic(self.path, b"a=root-1\nb=root-1\n")
        self.assertEqual(self.read(), b"a=root-1\nb=root-1\n")

    def test_the_new_file_is_synced_before_it_is_renamed(self):
        events = []
        real_replace = os.replace

        def replace(src, dst):
            events.append("replace")
            real_replace(src, dst)

        with mock.patch.object(os, "fsync", side_effect=lambda fd: events.append("fsync")), \
                mock.patch.object(os, "replace", side_effect=replace):
            ru.write_atomic(self.path, b"x\n")
        self.assertEqual(events[:2], ["fsync", "replace"])  # a directory sync may follow, on a POSIX host

    def test_a_failed_rename_keeps_the_old_file(self):
        with open(self.path, "wb") as f:
            f.write(b"old\n")
        with mock.patch.object(os, "replace", side_effect=OSError("boom")):
            with self.assertRaises(OSError):
                ru.write_atomic(self.path, b"new\n")
        self.assertEqual(self.read(), b"old\n")
        self.assertEqual(os.listdir(self.dir), ["slots"])

    def symlink(self, target, link):
        try:
            os.symlink(target, link)
        except (OSError, NotImplementedError, AttributeError):
            self.skipTest("symbolic links are not available here")

    def victim(self):
        path = os.path.join(self.dir, "victim")
        with open(path, "wb") as f:
            f.write(b"keep\n")
        return path

    def assert_victim_untouched(self, path):
        with open(path, "rb") as f:
            self.assertEqual(f.read(), b"keep\n")

    def test_a_slots_file_that_is_a_symbolic_link_is_refused(self):
        victim = self.victim()
        self.symlink(victim, self.path)
        with self.assertRaises(ru.UpdateError) as caught:
            ru.write_atomic(self.path, b"a=root-1\nb=root-2\n")
        self.assertIn("symbolic link", str(caught.exception))
        self.assert_victim_untouched(victim)
        self.assertEqual(sorted(os.listdir(self.dir)), ["slots", "victim"])  # no temporary file left behind

    def test_a_directory_that_is_a_symbolic_link_is_refused(self):
        real = os.path.join(self.dir, "real")
        os.mkdir(real)
        link = os.path.join(self.dir, "link")
        self.symlink(real, link)
        with self.assertRaises(ru.UpdateError) as caught:
            ru.write_atomic(os.path.join(link, "slots"), b"x\n")
        self.assertIn("symbolic link", str(caught.exception))
        self.assertEqual(os.listdir(real), [])

    def test_a_temporary_file_name_that_was_planted_is_not_written_through(self):
        victim = self.victim()
        self.symlink(victim, os.path.join(self.dir, ".slots.tmp"))
        ru.write_atomic(self.path, b"a=root-1\nb=root-1\n")
        self.assertEqual(self.read(), b"a=root-1\nb=root-1\n")
        self.assert_victim_untouched(victim)
        self.assertEqual(sorted(os.listdir(self.dir)), ["slots", "victim"])

    def test_a_stale_temporary_file_is_replaced(self):
        with open(os.path.join(self.dir, ".slots.tmp"), "wb") as f:
            f.write(b"left behind by a run that was killed\n")
        ru.write_atomic(self.path, b"a=root-1\nb=root-1\n")
        self.assertEqual(self.read(), b"a=root-1\nb=root-1\n")
        self.assertEqual(os.listdir(self.dir), ["slots"])


class DeviceTests(unittest.TestCase):
    """The block devices revive-update writes to: found by label and checked, never reached through a link to a plain
    file; and the disk and partition number that sysfs gives them."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="revive-dev-")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def symlink(self, target, link):
        try:
            os.symlink(target, link)
        except (OSError, NotImplementedError, AttributeError):
            self.skipTest("symbolic links are not available here")

    def plain_file(self, name):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(b"x")
        return path

    def test_a_label_that_is_not_a_plain_name_is_refused(self):
        for label in ("", "../boot_a", "a/b", "-x", ".hidden"):
            with self.assertRaises(ru.UpdateError, msg=label):
                ru.resolve_partition(label, self.dir)

    def test_a_label_that_does_not_exist_is_refused(self):
        with self.assertRaises(ru.UpdateError) as caught:
            ru.resolve_partition("boot_a", self.dir)
        self.assertIn("boot_a", str(caught.exception))

    def test_a_dangling_link_is_refused(self):
        self.symlink(os.path.join(self.dir, "nowhere"), os.path.join(self.dir, "boot_a"))
        with self.assertRaises(ru.UpdateError):
            ru.resolve_partition("boot_a", self.dir)

    def test_a_file_that_is_not_a_block_device_is_refused(self):
        self.plain_file("boot_a")
        with self.assertRaises(ru.UpdateError) as caught:
            ru.resolve_partition("boot_a", self.dir)
        self.assertIn("not a block device", str(caught.exception))

    def test_a_link_to_a_file_that_is_not_a_block_device_is_refused(self):
        self.symlink(self.plain_file("mmcblk0p6"), os.path.join(self.dir, "boot_a"))
        with self.assertRaises(ru.UpdateError) as caught:
            ru.resolve_partition("boot_a", self.dir)
        self.assertIn("not a block device", str(caught.exception))

    def test_a_link_to_a_block_device_resolves_to_the_node_not_the_link(self):
        node = self.plain_file("mmcblk0p6")
        self.symlink(node, os.path.join(self.dir, "boot_a"))
        with mock.patch.object(ru.stat, "S_ISBLK", return_value=True):  # a test cannot make a block device node
            self.assertEqual(ru.resolve_partition("boot_a", self.dir), os.path.realpath(node))

    def sysfs(self):
        """A little sysfs: devices/<disk>/<partition>/partition files, and the links of class/block to them."""
        devices, block = os.path.join(self.dir, "devices"), os.path.join(self.dir, "class", "block")
        os.makedirs(block)
        for n in (5, 6):
            node = os.path.join(devices, "mmcblk0", "mmcblk0p%d" % n)
            os.makedirs(node)
            with open(os.path.join(node, "partition"), "w") as f:
                f.write("%d\n" % n)
        self.symlink(os.path.join(devices, "mmcblk0"), os.path.join(block, "mmcblk0"))
        for n in (5, 6):
            self.symlink(os.path.join(devices, "mmcblk0", "mmcblk0p%d" % n), os.path.join(block, "mmcblk0p%d" % n))
        return block

    def test_the_disk_and_the_number_of_a_partition(self):
        block = self.sysfs()
        self.assertEqual(ru.find_disk("/dev/mmcblk0p6", block), ("/dev/mmcblk0", 6))
        self.assertEqual(ru.find_disk("/dev/mmcblk0p5", sysfs=block), ("/dev/mmcblk0", 5))

    def test_a_whole_disk_and_an_unknown_device_are_not_partitions(self):
        block = self.sysfs()
        for device in ("/dev/mmcblk0", "/dev/sdz9"):
            with self.assertRaises(ru.UpdateError, msg=device):
                ru.find_disk(device, block)

    def test_the_sector_size_is_512_when_sysfs_does_not_say(self):
        self.assertEqual(ru.Disks().sector_size("/dev/revive-no-such-disk"), 512)

    def test_the_head_of_a_disk_is_read(self):
        path = os.path.join(self.dir, "disk")
        with open(path, "wb") as f:
            f.write(b"0123456789")
        self.assertEqual(ru.Disks().read_head(path, 4), b"0123")


class NamingTests(unittest.TestCase):
    def test_the_system_after_the_first(self):
        self.assertEqual(ru.next_root_name(["root-1"], {"a": "root-1", "b": "root-1"}), "root-2")

    def test_numbers_compare_as_numbers(self):
        self.assertEqual(ru.next_root_name(["root-9", "root-10"], {"a": "root-9", "b": "root-10"}), "root-11")

    def test_a_name_in_the_slots_file_counts_even_when_the_subvolume_is_gone(self):
        self.assertEqual(ru.next_root_name(["root-1"], {"a": "root-1", "b": "root-7"}), "root-8")

    def test_a_leftover_counts(self):
        self.assertEqual(ru.next_root_name(["root-1", "root-5"], {"a": "root-1", "b": "root-1"}), "root-6")

    def test_other_names_are_not_numbered_systems(self):
        self.assertEqual(ru.next_root_name(["scratch", "root-x", "root-"], {}), "root-1")
        self.assertIsNone(ru.root_number("root-1a"))
        self.assertEqual(ru.root_number("root-12"), 12)


class PruneTests(unittest.TestCase):
    def test_deletes_what_neither_slot_names(self):
        slots = {"a": "root-3", "b": "root-2"}
        self.assertEqual(ru.prune_candidates(["root-1", "root-2", "root-3"], slots, "root-3"), ["root-1"])

    def test_nothing_to_delete_after_an_update(self):
        self.assertEqual(ru.prune_candidates(["root-1", "root-2"], {"a": "root-1", "b": "root-2"}, "root-2"), [])

    def test_never_the_running_system(self):
        # a slots file that does not match the boot: root-2 is running and no slot names it
        slots = {"a": "root-3", "b": "root-4"}
        self.assertEqual(ru.prune_candidates(["root-1", "root-2", "root-3", "root-4"], slots, "root-2"), ["root-1"])

    def test_an_update_that_is_being_made_is_left_alone(self):
        slots = {"a": "root-1", "b": "root-2"}
        self.assertEqual(ru.prune_candidates(["root-1", "root-2", "root-3"], slots, "root-2"), [])

    def test_only_numbered_systems_oldest_first(self):
        existing = ["root-10", "root-9", "root-2", "root-1", "scratch", "root-x", "root-11"]
        self.assertEqual(ru.prune_candidates(existing, {"a": "root-11", "b": "root-11"}, "root-11"),
                         ["root-1", "root-2", "root-9", "root-10"])

    def test_nothing_is_deleted_when_no_slot_names_a_numbered_system(self):
        self.assertEqual(ru.prune_candidates(["root-1", "root-2"], {"a": "scratch", "b": "scratch"}, "scratch"), [])


class MountInfoAndCmdlineTests(unittest.TestCase):
    def test_the_subvolume_of_the_root_mount(self):
        self.assertEqual(ru.parse_running_system(mountinfo("root-2")), "root-2")

    def test_the_last_mount_of_slash_counts(self):
        self.assertEqual(ru.parse_running_system("19 1 0:5 / / rw - rootfs rootfs rw\n" + mountinfo("root-3")), "root-3")

    def test_the_subvol_option_is_enough(self):
        line = "29 1 0:26 / / rw - btrfs /dev/mmcblk0p21 rw,subvolid=257,subvol=/@revive/root-4\n"
        self.assertEqual(ru.parse_running_system(line), "root-4")

    def test_a_root_that_is_not_one_of_ours(self):
        self.assertIsNone(ru.parse_running_system(mountinfo(None)))
        self.assertIsNone(ru.parse_running_system("29 1 0:26 /@home / rw - btrfs /dev/x rw,subvol=/@home\n"))
        self.assertIsNone(ru.parse_running_system("29 1 0:26 /@revive/ / rw - btrfs /dev/x rw,subvol=/@revive/\n"))
        self.assertIsNone(ru.parse_running_system("30 29 0:6 / /dev rw - devtmpfs dev rw\n"))
        self.assertIsNone(ru.parse_running_system(""))

    def test_the_device_that_backs_the_root(self):
        self.assertEqual(ru.parse_root_device(mountinfo("root-2")), ROOT_DEVICE)
        # the last line for / counts here too
        self.assertEqual(ru.parse_root_device("19 1 0:5 / / rw - rootfs rootfs rw\n" + mountinfo("root-3")), ROOT_DEVICE)

    def test_no_device_when_the_root_is_not_btrfs_on_a_device_node(self):
        for text in (mountinfo(None), "19 1 0:5 / / rw - rootfs rootfs rw\n",
                     "29 1 0:26 /@revive/root-1 / rw - btrfs lp_root rw\n",
                     "30 29 0:6 / /dev rw - devtmpfs dev rw\n", ""):
            self.assertIsNone(ru.parse_root_device(text), text)

    def test_the_slot_suffix_on_the_kernel_command_line(self):
        self.assertEqual(ru.parse_slot_suffix(cmdline_text("a")), "a")
        self.assertEqual(ru.parse_slot_suffix(cmdline_text("b")), "b")
        self.assertEqual(ru.parse_slot_suffix("androidboot.slot_suffix=_b"), "b")  # the only word, no newline

    def test_no_slot_suffix(self):
        for text in ("", "console=tty0\n", "androidboot.slot_suffix=_c", "androidboot.slot_suffix=",
                     "xandroidboot.slot_suffix=_a", "androidboot.slot_suffix=_ab"):
            self.assertIsNone(ru.parse_slot_suffix(text), text)

    def test_the_checksum_in_the_output_of_sha256sum(self):
        digest = "ab" * 32
        self.assertEqual(ru.parse_sha256("%s  /dev/mmcblk0p5\n" % digest), digest)
        self.assertEqual(ru.parse_sha256("sha256sum: a warning\n%s  x\n" % digest.upper()), digest)
        for text in ("", "nothing\n", "abc  x\n", digest):  # the last one has no file name after it
            self.assertIsNone(ru.parse_sha256(text), text)

    def test_sizes(self):
        self.assertEqual(ru.parse_size("67108864\n"), 67108864)
        for text in ("", "x", "0", "-5"):
            with self.assertRaises(ru.UpdateError):
                ru.parse_size(text)


# ---------------------------------------------------------------- the partition table

def parsed(table, **kwargs):
    return ru.parse_gpt(gpt_image(table, **kwargs))


class GptParseTests(unittest.TestCase):
    def test_the_entries_of_a_table(self):
        entries = parsed(factory_table("a"))
        by_name = {entry.name: entry for entry in entries}
        self.assertEqual(len(entries), 2 + 2 * len(PAIRS) + 1)  # the empty entry is left out
        self.assertNotIn(3, [entry.number for entry in entries])  # but it is counted: numbers are places in the table
        boot_a, boot_b = by_name["boot_a"], by_name["boot_b"]
        self.assertEqual((boot_a.number, boot_a.type_guid, boot_a.attributes), (6, BOOT_GUID, 0x007F000000000000))
        self.assertEqual((boot_b.number, boot_b.type_guid, boot_b.attributes), (25, INACTIVE_GUID, 1 << 49))
        self.assertEqual(ru.partition_sectors(boot_a), 131072)
        self.assertEqual(by_name["userdata"].number, 42)
        self.assertEqual([entry.number for entry in entries], sorted(entry.number for entry in entries))

    def test_a_type_guid_is_decoded_from_the_layout_of_the_uefi_spec(self):
        table = factory_table("a")
        offset = 1024 + (number(table, "system_a") - 1) * 128  # the entry array starts at LBA 2
        image = gpt_image(table)
        self.assertEqual(image[offset:offset + 16], bytes.fromhex("11b0d797da543548b3c4917ad6e73d74"))
        self.assertEqual({e.name: e for e in ru.parse_gpt(image)}["system_a"].type_guid,
                         "97D7B011-54DA-4835-B3C4-917AD6E73D74")

    def test_a_name_is_read_as_utf16_up_to_the_first_nul(self):
        table = [part("abc\0def", BOOT_GUID, 0, 100, 199), part("ünïሴ", BOOT_GUID, 0, 200, 299)]
        self.assertEqual([entry.name for entry in parsed(table)], ["abc", "ünïሴ"])

    def test_a_table_with_4096_byte_sectors(self):
        table = factory_table("b")
        self.assertEqual(ru.parse_gpt(gpt_image(table, sector=4096), 4096), parsed(table))

    def refuses(self, data, word, sector=512):
        with self.assertRaises(ru.UpdateError) as caught:
            ru.parse_gpt(data, sector)
        self.assertIn(word, str(caught.exception))

    def damaged(self, offset):
        data = bytearray(gpt_image(factory_table("a")))
        data[offset] ^= 1
        return bytes(data)

    def test_a_missing_signature(self):
        self.refuses(self.damaged(512), "signature")
        self.refuses(bytes(2048), "signature")

    def test_a_header_whose_crc32_does_not_match(self):
        self.refuses(self.damaged(512 + 40), "CRC32 of the header")  # a bit of the first usable LBA

    def test_an_entry_array_whose_crc32_does_not_match(self):
        self.refuses(self.damaged(1024 + 5 * 128 + 48), "CRC32 of the entry array")  # a bit of an attribute

    def test_a_header_that_is_not_at_lba_1(self):
        self.refuses(gpt_image(factory_table("a"), this_lba=2), "LBA 2")

    def test_too_little_data(self):
        self.refuses(bytes(600), "not even the header")
        self.refuses(gpt_image(factory_table("a"))[:10000], "not within")


class PairTests(unittest.TestCase):
    def test_nineteen_pairs_in_table_order_of_the_a_side(self):
        pairs = ru.slot_pairs(parsed(factory_table("a")))
        self.assertEqual(len(pairs), 19)
        self.assertEqual([pair.base for pair in pairs], list(PAIRS))
        for pair in pairs:
            self.assertEqual((pair.a.name, pair.b.name), (pair.base + "_a", pair.base + "_b"))

    def test_a_partition_without_its_partner_is_not_a_pair(self):
        table = factory_table("a") + [part("extra_a", INACTIVE_GUID, 0, 9000000, 9000099),
                                      part("lonely_b", INACTIVE_GUID, 0, 9000100, 9000199),
                                      part("_a", INACTIVE_GUID, 0, 9000200, 9000299),
                                      part("_b", INACTIVE_GUID, 0, 9000300, 9000399)]
        self.assertEqual([pair.base for pair in ru.slot_pairs(parsed(table))], list(PAIRS))

    def test_two_partitions_with_one_slot_name_are_refused(self):
        table = factory_table("a") + [part("boot_a", INACTIVE_GUID, 0, 9000000, 9000099)]
        with self.assertRaises(ru.UpdateError) as caught:
            ru.slot_pairs(parsed(table))
        self.assertIn("two partitions are named boot_a", str(caught.exception))

    def test_two_partitions_with_any_other_name_do_not_matter(self):
        table = factory_table("a") + [part("misc", INACTIVE_GUID, 0, 9000000, 9000099)]
        self.assertEqual(len(ru.slot_pairs(parsed(table))), 19)


class ParityTests(unittest.TestCase):
    def problems(self, table, running):
        return ru.parity_problems(parsed(table), running)

    def test_the_factory_table_is_in_parity_for_its_active_slot(self):
        for slot in "ab":
            self.assertEqual(self.problems(factory_table(slot), slot), [])

    def test_the_wrong_running_slot(self):
        problems = self.problems(factory_table("a"), "b")  # the table says a, this boot is b
        self.assertEqual(len(problems), 4)
        self.assertIn("say slot a, but this is slot b", problems[0])
        self.assertTrue(problems[1].startswith("boot_b has type GUID " + INACTIVE_GUID), problems)
        self.assertTrue(problems[2].startswith("system_b has type GUID " + INACTIVE_GUID), problems)
        self.assertTrue(problems[3].startswith("boot_a has type GUID " + BOOT_GUID), problems)

    def test_flipping_only_the_attribute_bits_is_not_enough(self):
        table = factory_table("a")
        find(table, "boot_b")["attributes"], find(table, "boot_a")["attributes"] = 0x7F << 48, 1 << 49
        self.assertEqual(ru.active_slot(parsed(table)), "b")  # the bits say b ...
        problems = self.problems(table, "b")  # ... the type GUIDs do not
        self.assertEqual(len(problems), 3)
        self.assertTrue(problems[0].startswith("boot_b has type GUID " + INACTIVE_GUID), problems)

    def test_a_wrong_guid_on_the_running_slots_system(self):
        table = factory_table("a")
        find(table, "system_a")["guid"] = INACTIVE_GUID
        problems = self.problems(table, "a")
        self.assertEqual(len(problems), 1)
        self.assertIn("system_a has type GUID " + INACTIVE_GUID, problems[0])
        self.assertIn("wants " + SYSTEM_GUID, problems[0])

    def test_a_missing_partition(self):
        table = factory_table("a")
        table[table.index(find(table, "system_a"))] = None
        self.assertEqual(self.problems(table, "a"), ["there is no partition system_a"])

    def test_no_boot_partitions_at_all(self):
        problems = self.problems([part("misc", BOOT_GUID, 0, 100, 199)], "a")
        self.assertEqual(len(problems), 4)
        self.assertIn("no clear slot", problems[0])
        self.assertEqual(problems[1:], ["there is no partition boot_a", "there is no partition system_a",
                                        "there is no partition boot_b"])

    def test_the_active_slot_is_the_active_one_with_the_higher_priority(self):
        table = factory_table("a")
        self.assertEqual(ru.active_slot(parsed(table)), "a")
        find(table, "boot_b")["attributes"] = (1 << 50) | (2 << 48)  # both active, a has priority 3 and b 2
        self.assertEqual(ru.active_slot(parsed(table)), "a")
        find(table, "boot_b")["attributes"] = (1 << 50) | (3 << 48)  # the same priority: nobody can say
        self.assertIsNone(ru.active_slot(parsed(table)))
        self.assertIn("no clear slot", self.problems(table, "a")[0])
        find(table, "boot_b")["attributes"] = (1 << 50) | (3 << 48) | (1 << 54)  # other bits do not change that
        self.assertIsNone(ru.active_slot(parsed(table)))
        find(table, "boot_a")["attributes"] = 0  # neither is active
        find(table, "boot_b")["attributes"] = 0
        self.assertIsNone(ru.active_slot(parsed(table)))

    def test_the_slot_must_be_a_slot(self):
        with self.assertRaises(ru.UpdateError):
            ru.parity_problems(parsed(factory_table("a")), "c")


class TableStateTests(unittest.TestCase):
    """How the table stands for the running slot: right for it, right for the other one (a switch that no restart has
    followed), or neither."""

    def state(self, table, running):
        return ru.table_state(parsed(table), running)

    def test_the_factory_table_is_ok_for_its_active_slot(self):
        for slot in "ab":
            self.assertEqual(self.state(factory_table(slot), slot), ru.TableState("ok", slot, []))

    def test_a_table_that_is_right_for_the_other_slot_is_a_pending_switch(self):
        for running, other in (("a", "b"), ("b", "a")):
            self.assertEqual(self.state(factory_table(other), running), ru.TableState("pending", other, []))

    def test_the_table_after_a_switch_is_pending_for_the_slot_that_was_left_and_ok_for_the_new_one(self):
        after = switched_table(factory_table("a"), "b")
        self.assertEqual(self.state(after, "a"), ru.TableState("pending", "b", []))
        self.assertEqual(self.state(after, "b"), ru.TableState("ok", "b", []))

    def test_attribute_bits_alone_are_broken_for_the_slot_they_name(self):
        table = factory_table("a")
        find(table, "boot_b")["attributes"], find(table, "boot_a")["attributes"] = 0x7F << 48, 1 << 49
        for running in "ab":
            state = self.state(table, running)
            self.assertEqual((state.kind, state.slot), ("broken", "b"))
            self.assertTrue(state.problems[0].startswith("boot_b has type GUID " + INACTIVE_GUID), state.problems)

    def test_a_table_with_no_clear_slot_is_checked_for_the_running_slot(self):
        table = factory_table("a")
        find(table, "boot_b")["attributes"] = (1 << 50) | (3 << 48)  # both active, with the same priority
        state = self.state(table, "a")
        self.assertEqual((state.kind, state.slot), ("broken", "a"))
        self.assertIn("no clear slot", state.problems[0])

    def test_the_slot_must_be_a_slot(self):
        with self.assertRaises(ru.UpdateError):
            ru.table_state(parsed(factory_table("a")), "c")

    def test_the_messages_say_the_way_out(self):
        self.assertIn("restart first, or rollback to cancel", ru.pending_message("a"))
        broken = ru.broken_table_message(ru.TableState("broken", "a", ["boot_a has type GUID X"]), "b")
        self.assertIn("for slot a (its boot attributes name slot a, this is slot b): boot_a has type GUID X", broken)
        self.assertIn("Nothing was changed", broken)
        same = ru.broken_table_message(ru.TableState("broken", "b", ["p"]), "b")
        self.assertNotIn("its boot attributes name", same)

    def test_the_refusal_of_the_check_before_the_switch_says_what_it_can_vouch_for(self):
        problems = ["boot_a has type GUID X where the bootloader wants Y", "second"]
        listed = "for slot a: boot_a has type GUID X where the bootloader wants Y; second. "
        before = ru.parity_refusal("a", problems, False)  # a rollback: nothing has been written
        self.assertIn(listed + "Nothing was changed (", before)
        after = ru.parity_refusal("a", problems, True)  # an update: the other slot and revive/slots have been
        self.assertIn(listed + "The partition table was not changed (", after)
        self.assertNotIn("Nothing was changed", after)
        for text in (before, after):
            self.assertIn("`revive-update status` shows this check", text)


class SwitchVerdictTests(unittest.TestCase):
    """What the table read back after sgdisk says about the switch."""

    def verdict(self, table, new, failed):
        return ru.switch_verdict(None if table is None else parsed(table), new, failed)

    def test_a_table_that_is_right_for_the_new_slot_is_switched_whatever_sgdisk_said(self):
        after = switched_table(factory_table("a"), "b")
        self.assertEqual(self.verdict(after, "b", False), "switched")
        self.assertEqual(self.verdict(after, "b", True), "switched")

    def test_a_failed_sgdisk_and_a_table_as_it_was_is_unchanged(self):
        self.assertEqual(self.verdict(factory_table("a"), "b", True), "unchanged")

    def test_a_table_that_did_not_change_while_sgdisk_said_it_worked_is_broken(self):
        self.assertEqual(self.verdict(factory_table("a"), "b", False), "broken")

    def test_anything_else_is_broken(self):
        half = factory_table("a")
        find(half, "boot_b")["attributes"] = 0x3F << 48  # only the attribute bits of one partition were written
        for failed in (True, False):
            self.assertEqual(self.verdict(half, "b", failed), "broken")
            self.assertEqual(self.verdict(None, "b", failed), "broken")  # a table that cannot be read back


class AbandonSummaryTests(unittest.TestCase):
    """What a failed update says it leaves written."""

    def test_nothing_written(self):
        self.assertEqual(ru.written_summary("b", [], False, False), "")
        self.assertIn("revive/slots could not be read back and was written again as it was before the update",
                      ru.written_summary("b", ["boot partition boot_b"], None, True, True))
        self.assertIn("revive/slots could not be read back and could NOT be written again",
                      ru.written_summary("b", ["boot partition boot_b"], None, False, True))

    def test_the_firmware_copies_and_the_boot_partition(self):
        text = ru.written_summary("b", ["firmware keymaster_b", "boot partition boot_b"], False, False)
        self.assertEqual(text, "firmware keymaster_b, boot partition boot_b (slot b, which is not the active slot)")

    def test_the_slots_file(self):
        written = ["boot partition boot_b"]
        self.assertIn("revive/slots was rewritten and put back as it was", ru.written_summary("b", written, True, True))
        self.assertIn("revive/slots was rewritten and could NOT be put back", ru.written_summary("b", written, True, False))

    def test_a_rewrite_that_got_nowhere_is_said_so_next_to_what_was_written(self):
        written = ["boot partition boot_b"]
        self.assertEqual(ru.written_summary("b", written, False, False, True),
                         "boot partition boot_b (slot b, which is not the active slot); revive/slots was not rewritten")
        # a write that was never begun says nothing about the file, and with nothing else written there is nothing to add to
        self.assertEqual(ru.written_summary("b", written, False, False),
                         "boot partition boot_b (slot b, which is not the active slot)")
        self.assertEqual(ru.written_summary("b", [], False, False, True), "")

    def test_the_file_decides_not_the_claim_that_a_write_was_begun(self):
        written = ["boot partition boot_b"]
        for started in (False, True):
            self.assertIn("revive/slots was rewritten and put back as it was",
                          ru.written_summary("b", written, True, True, started))


class SlotsFileStateTests(unittest.TestCase):
    """Was revive/slots rewritten? Judged from the file on the disk against what it was before the update."""

    def test_the_same_bytes_or_no_file_both_times_is_not_a_rewrite(self):
        self.assertFalse(ru.slots_rewritten(b"a=root-1\nb=root-1\n", b"a=root-1\nb=root-1\n"))
        self.assertFalse(ru.slots_rewritten(None, None))
        self.assertFalse(ru.slots_rewritten(b"", b""))

    def test_anything_else_is_a_rewrite(self):
        self.assertTrue(ru.slots_rewritten(b"a=root-1\nb=root-2\n", b"a=root-1\nb=root-1\n"))
        self.assertTrue(ru.slots_rewritten(b"a=root-1\nb=root-2\n", None))  # a file that the update made
        self.assertTrue(ru.slots_rewritten(None, b"a=root-1\nb=root-1\n"))  # a file that is gone
        self.assertTrue(ru.slots_rewritten(b"", None))  # an empty file is not no file

    def test_the_file_is_read_as_bytes_or_as_none(self):
        folder = tempfile.mkdtemp(prefix="revive-read-")
        self.addCleanup(shutil.rmtree, folder, True)
        path = os.path.join(folder, "slots")
        self.assertIsNone(ru.read_optional(path))
        with open(path, "wb") as f:
            f.write(b"a=root-1\r\n")
        self.assertEqual(ru.read_optional(path), b"a=root-1\r\n")  # bytes: nothing is decoded or translated
        with self.assertRaises(OSError):  # anything but a missing file is an error, not "no file"
            ru.read_optional(folder)


def fake_stat(mode, ino=1):
    return os.stat_result((mode, ino, 0, 1, 0, 0, 0, 0, 0, 0))


class SubvolumeTests(unittest.TestCase):
    """What counts as a system on the top level: a real subvolume, never a link and never a plain directory."""

    def test_a_directory_with_inode_256_is_a_subvolume_root(self):
        self.assertTrue(ru.is_subvolume(fake_stat(stat.S_IFDIR | 0o755, 256)))

    def test_a_plain_directory_is_not(self):
        self.assertFalse(ru.is_subvolume(fake_stat(stat.S_IFDIR | 0o755, 257)))

    def test_a_link_or_a_file_with_that_inode_number_is_not(self):
        self.assertFalse(ru.is_subvolume(fake_stat(stat.S_IFLNK | 0o777, 256)))
        self.assertFalse(ru.is_subvolume(fake_stat(stat.S_IFREG | 0o644, 256)))

    def test_inside_is_compared_with_the_separator(self):
        base = os.path.join(os.sep, "run", "x", "root-1")
        self.assertTrue(ru.is_inside(os.path.join(base, "boot", "revive", "boot.img"), base))
        self.assertFalse(ru.is_inside(base, base))
        self.assertFalse(ru.is_inside(os.path.join(os.sep, "run", "x", "root-10", "boot.img"), base))
        self.assertFalse(ru.is_inside(os.path.join(os.sep, "etc", "passwd"), base))


class BootImagePathTests(unittest.TestCase):
    """The new system's boot image is found below the snapshot, one component at a time."""

    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="revive-snap-")
        self.addCleanup(shutil.rmtree, self.root, True)

    def make_image(self, data=b"ANDROID!"):
        folder = os.path.join(self.root, "boot", "revive")
        os.makedirs(folder, exist_ok=True)
        path = os.path.join(folder, "boot.img")
        with open(path, "wb") as f:
            f.write(data)
        return path

    def lstat_with_links(self, *links):
        """os.lstat, except that the paths below the root that are named here ("boot/revive") look like symbolic links."""
        keys = {os.path.normcase(os.path.normpath(os.path.join(self.root, *link.split("/")))) for link in links}

        def lstat(path):
            if os.path.normcase(os.path.normpath(path)) in keys:
                return fake_stat(stat.S_IFLNK | 0o777)
            return os.lstat(path)

        return lstat

    def test_the_path_of_a_plain_image(self):
        path = self.make_image()
        found = ru.boot_image_path(self.root)
        self.assertEqual(found, self.root + "/boot/revive/boot.img")  # the checked path itself is what dd reads
        self.assertEqual(os.path.realpath(found), os.path.realpath(path))

    def test_none_when_the_system_has_no_image(self):
        self.assertIsNone(ru.boot_image_path(self.root))  # no /boot at all
        os.makedirs(os.path.join(self.root, "boot", "revive"))
        self.assertIsNone(ru.boot_image_path(self.root))  # no boot.img

    def test_a_link_at_any_component_is_refused(self):
        self.make_image()
        for link in ("boot", "boot/revive", "boot/revive/boot.img"):
            with self.assertRaises(ru.UpdateError, msg=link) as caught:
                ru.boot_image_path(self.root, self.lstat_with_links(link))
            self.assertIn("/%s of the new system is a symbolic link" % link, str(caught.exception))

    def test_a_link_is_refused_even_when_nothing_is_behind_it(self):
        with self.assertRaises(ru.UpdateError) as caught:  # a dangling link: lstat does not follow it
            ru.boot_image_path(self.root, self.lstat_with_links("boot"))
        self.assertIn("symbolic link", str(caught.exception))

    def test_a_real_link_to_a_directory_outside_is_refused(self):
        outside = tempfile.mkdtemp(prefix="revive-outside-")
        self.addCleanup(shutil.rmtree, outside, True)
        os.makedirs(os.path.join(outside, "revive"))
        with open(os.path.join(outside, "revive", "boot.img"), "wb") as f:
            f.write(b"ANDROID!")
        try:
            os.symlink(outside, os.path.join(self.root, "boot"))
        except (OSError, NotImplementedError, AttributeError):
            self.skipTest("symbolic links are not available here")
        with self.assertRaises(ru.UpdateError) as caught:
            ru.boot_image_path(self.root)
        self.assertIn("/boot of the new system is a symbolic link", str(caught.exception))

    def test_an_image_that_is_not_a_regular_file_is_refused(self):
        os.makedirs(os.path.join(self.root, "boot", "revive", "boot.img"))  # a directory (a FIFO would hang the read)
        with self.assertRaises(ru.UpdateError) as caught:
            ru.boot_image_path(self.root)
        self.assertIn("not a regular file", str(caught.exception))

    def test_a_part_of_the_path_that_is_not_a_directory_is_refused(self):
        os.makedirs(os.path.join(self.root, "boot"))
        with open(os.path.join(self.root, "boot", "revive"), "wb") as f:
            f.write(b"x")
        with self.assertRaises(ru.UpdateError) as caught:
            ru.boot_image_path(self.root)
        self.assertIn("/boot/revive of the new system is not a directory", str(caught.exception))

    def test_an_image_whose_real_path_leaves_the_snapshot_is_refused(self):
        self.make_image()
        outside = os.path.join(os.path.dirname(os.path.realpath(self.root)), "elsewhere", "boot.img")

        def realpath(path):
            return outside if path.endswith("boot.img") else os.path.realpath(path)

        with self.assertRaises(ru.UpdateError) as caught:
            ru.boot_image_path(self.root, realpath=realpath)
        self.assertIn("leads outside", str(caught.exception))


class SwitchCommandTests(unittest.TestCase):
    def switch(self, active, table=None):
        """(table, sgdisk argv, the table after sgdisk ran it, the new slot) for a phone that runs `active`."""
        table = table or factory_table(active)
        new = "b" if active == "a" else "a"
        argv = ru.sgdisk_command(DISK, parsed(table), new)
        after = copy_table(table)
        apply_sgdisk(after, argv)
        return table, argv, after, new

    def test_a_to_b_is_one_sgdisk_on_the_disk(self):
        table, argv, after, new = self.switch("a")
        self.assertEqual((argv[0], argv[-1]), ("sgdisk", DISK))
        self.assertEqual(argv.count("sgdisk"), 1)
        self.assertEqual(set(argv[1:-1:2]), {"-t", "-A"})  # the options come as flag and value
        self.assertEqual(argv, expected_sgdisk(table, "b"))

    def test_the_type_guids_of_every_pair_swap_places(self):
        table, argv, after, new = self.switch("a")
        for base in PAIRS:
            self.assertEqual(find(after, base + "_a")["guid"], find(table, base + "_b")["guid"], base)
            self.assertEqual(find(after, base + "_b")["guid"], find(table, base + "_a")["guid"], base)
        self.assertEqual(find(after, "boot_b")["guid"], BOOT_GUID)  # the GUIDs the bootloader checks
        self.assertEqual(find(after, "system_b")["guid"], SYSTEM_GUID)
        self.assertEqual(find(after, "boot_a")["guid"], INACTIVE_GUID)
        # which is the table the factory ROM has for slot b
        self.assertEqual([p and p["guid"] for p in after], [p and p["guid"] for p in factory_table("b")])

    def test_the_attribute_bits_of_the_boot_partitions_are_exact(self):
        table, argv, after, new = self.switch("a")
        # boot_b: priority 3, active, retry count 7, not successful, bootable: bits 48-53 set, 54 and 55 clear
        self.assertEqual(find(after, "boot_b")["attributes"], 0x3F << 48)
        # boot_a (was 0x7F << 48): priority 2, not active; retry count and successful as they were
        self.assertEqual(find(after, "boot_a")["attributes"], 0x7A << 48)
        options = list(zip(argv[1:-1:2], argv[2:-1:2]))
        boot_b, boot_a = number(table, "boot_b"), number(table, "boot_a")
        self.assertEqual([v for f, v in options if f == "-A" and v.startswith("%d:" % boot_b)],
                         ["%d:%s" % (boot_b, bit) for bit in ("set:48", "set:49", "set:50", "set:51", "set:52",
                                                              "set:53", "clear:54", "clear:55")])
        self.assertEqual([v for f, v in options if f == "-A" and v.startswith("%d:" % boot_a)],
                         ["%d:%s" % (boot_a, bit) for bit in ("clear:50", "clear:48", "set:49")])

    def test_the_active_bit_moves_with_the_slot(self):
        table, argv, after, new = self.switch("a")
        for base in PAIRS:
            self.assertEqual((find(after, base + "_b")["attributes"] >> 50) & 1, 1, base)
            self.assertEqual((find(after, base + "_a")["attributes"] >> 50) & 1, 0, base)
        for name in ("misc", "persist", "userdata"):  # a partition of no slot is not touched
            self.assertEqual(find(after, name), find(table, name))

    def test_b_to_a_is_the_same_the_other_way_round(self):
        table, argv, after, new = self.switch("b")
        self.assertEqual(argv, expected_sgdisk(table, "a"))
        self.assertEqual([p and p["guid"] for p in after], [p and p["guid"] for p in factory_table("a")])
        self.assertEqual(find(after, "boot_a")["attributes"], 0x3F << 48)
        self.assertEqual(find(after, "boot_b")["attributes"], 0x7A << 48)
        for base in PAIRS:
            self.assertEqual((find(after, base + "_a")["attributes"] >> 50) & 1, 1, base)
            self.assertEqual((find(after, base + "_b")["attributes"] >> 50) & 1, 0, base)

    def test_the_switched_table_is_in_parity_for_the_new_slot_and_not_for_the_old_one(self):
        for active in "ab":
            table, argv, after, new = self.switch(active)
            self.assertEqual(ru.active_slot(parsed(after)), new)
            self.assertEqual(ru.parity_problems(parsed(after), new), [])
            self.assertNotEqual(ru.parity_problems(parsed(after), active), [])

    def test_a_partition_that_is_in_no_pair_only_has_its_active_bit_moved(self):
        table = factory_table("a") + [part("extra_a", "11111111-2222-3333-4444-555555555555", 1 << 50, 9000000, 9000099),
                                      part("other_b", "11111111-2222-3333-4444-666666666666", 0, 9000100, 9000199)]
        table, argv, after, new = self.switch("a", table)
        self.assertEqual(find(after, "extra_a"), dict(find(table, "extra_a"), attributes=0))
        self.assertEqual(find(after, "other_b"), dict(find(table, "other_b"), attributes=1 << 50))  # type GUID kept

    def test_the_switch_needs_both_boot_partitions_and_a_slot(self):
        table = factory_table("a")
        table[table.index(find(table, "boot_b"))] = None
        with self.assertRaises(ru.UpdateError):
            ru.sgdisk_command(DISK, parsed(table), "b")
        with self.assertRaises(ru.UpdateError):
            ru.sgdisk_command(DISK, parsed(factory_table("a")), "c")


class FirmwareDecisionTests(unittest.TestCase):
    def setUp(self):
        self.pairs = ru.slot_pairs(parsed(factory_table("a")))

    def digests(self, differ=()):
        """The checksum of every partition: the same in both slots, but not for the pairs named in `differ`."""
        digests = {}
        for pair in self.pairs:
            digests[pair.a.name] = digests[pair.b.name] = "same:" + pair.base
            if pair.base in differ:
                digests[pair.b.name] = "other:" + pair.base
        return digests

    def names(self, copies):
        return [(source.name, target.name) for source, target in copies]

    def test_only_what_differs_goes_from_the_running_slot_to_the_other(self):
        copies = ru.firmware_copies(self.pairs, self.digests(("keymaster", "mdtpsecapp")), "a")
        self.assertEqual(self.names(copies), [("keymaster_a", "keymaster_b"), ("mdtpsecapp_a", "mdtpsecapp_b")])

    def test_the_other_way_round_when_slot_b_runs(self):
        copies = ru.firmware_copies(self.pairs, self.digests(("keymaster", "mdtpsecapp")), "b")
        self.assertEqual(self.names(copies), [("keymaster_b", "keymaster_a"), ("mdtpsecapp_b", "mdtpsecapp_a")])

    def test_nothing_is_copied_when_all_is_the_same(self):
        self.assertEqual(ru.firmware_copies(self.pairs, self.digests(), "a"), [])

    def test_boot_and_system_are_never_copied(self):
        self.assertEqual(ru.firmware_copies(self.pairs, self.digests(("boot", "system")), "a"), [])
        copies = ru.firmware_copies(self.pairs, self.digests(PAIRS), "a")
        self.assertEqual(len(copies), len(PAIRS) - 2)
        self.assertEqual(sorted({source.name[:-2] for source, target in copies}), sorted(set(PAIRS) - {"boot", "system"}))

    def test_vendor_is_copied_like_the_firmware_pairs(self):
        # revive mounts vendor_<slot>, so the slot that boots next needs the same one
        self.assertEqual(self.names(ru.firmware_copies(self.pairs, self.digests(("vendor",)), "a")),
                         [("vendor_a", "vendor_b")])
        self.assertEqual(self.names(ru.firmware_copies(self.pairs, self.digests(("vendor",)), "b")),
                         [("vendor_b", "vendor_a")])

    def test_the_slot_must_be_a_slot(self):
        with self.assertRaises(ru.UpdateError):
            ru.firmware_copies(self.pairs, self.digests(), "c")

    def test_the_sizes_of_the_pairs_that_are_written_must_match(self):
        ru.check_pair_sizes(self.pairs)  # the factory table passes
        for base in ("modem", "boot", "vendor"):
            table = factory_table("a")
            find(table, base + "_b")["last"] -= 1
            with self.assertRaises(ru.UpdateError) as caught:
                ru.check_pair_sizes(ru.slot_pairs(parsed(table)))
            self.assertIn("%s_a and %s_b differ in size" % (base, base), str(caught.exception))
        table = factory_table("a")  # system is never written, so its size does not matter
        find(table, "system_b")["last"] -= 1
        ru.check_pair_sizes(ru.slot_pairs(parsed(table)))


# ---------------------------------------------------------------- the checks

class GuardTests(unittest.TestCase):
    def check(self, slots, current="a", running="root-1", existing=("root-1",), free=GIB, min_free=512 * MIB):
        ru.check_update(slots, current, running, list(existing), free, min_free)

    def test_a_fresh_flash_may_update(self):
        self.check({"a": "root-1", "b": "root-1"})

    def test_after_an_update_either_slot_may_update(self):
        slots, existing = {"a": "root-1", "b": "root-2"}, ("root-1", "root-2")
        self.check(slots, current="a", running="root-1", existing=existing)
        self.check(slots, current="b", running="root-2", existing=existing)

    def test_refused_when_the_other_slot_names_the_running_system(self):
        # slot a should boot root-3, but the initramfs fell back to root-1, which is what slot b names
        with self.assertRaises(ru.UpdateError) as caught:
            self.check({"a": "root-3", "b": "root-1"}, existing=("root-1", "root-3"))
        message = str(caught.exception)
        self.assertIn("the running system (root-1) is the one slot b boots", message)
        self.assertIn("slot a boots root-3", message)
        self.assertIn("names the running system", message)

    def test_refused_when_the_running_system_is_not_what_the_slots_file_says(self):
        with self.assertRaises(ru.UpdateError) as caught:
            self.check({"a": "root-3", "b": "root-2"}, existing=("root-1", "root-2", "root-3"))
        self.assertIn("root-3", str(caught.exception))

    def test_refused_when_the_running_system_is_not_a_subvolume_of_ours(self):
        with self.assertRaises(ru.UpdateError):
            self.check({"a": "root-1", "b": "root-1"}, running=None)

    def test_refused_when_the_running_system_is_not_on_the_top_level(self):
        with self.assertRaises(ru.UpdateError):
            self.check({"a": "root-1", "b": "root-1"}, existing=())

    def test_refused_without_the_space(self):
        with self.assertRaises(ru.UpdateError) as caught:
            self.check({"a": "root-1", "b": "root-1"}, free=100 * MIB)
        self.assertIn("100 MiB", str(caught.exception))
        self.assertIn("512 MiB", str(caught.exception))

    def test_exactly_the_space_is_enough(self):
        self.check({"a": "root-1", "b": "root-1"}, free=512 * MIB)

    def test_rollback_needs_a_system_to_go_back_to(self):
        ru.check_rollback({"a": "root-1", "b": "root-2"}, "b", "root-2", ["root-1", "root-2"])
        with self.assertRaises(ru.UpdateError):  # slot a names root-1, which is gone
            ru.check_rollback({"a": "root-1", "b": "root-2"}, "b", "root-2", ["root-2"])

    def test_rollback_refuses_when_both_slots_boot_the_same_system(self):
        with self.assertRaises(ru.UpdateError) as caught:
            ru.check_rollback({"a": "root-1", "b": "root-1"}, "a", "root-1", ["root-1"])
        self.assertIn("same system", str(caught.exception))

    def test_the_boot_image(self):
        ru.check_boot_image(b"ANDROID!", 25 * MIB, 64 * MIB)
        ru.check_boot_image(b"ANDROID!", 64 * MIB, 64 * MIB)
        with self.assertRaises(ru.UpdateError):
            ru.check_boot_image(b"\x1f\x8b\x08\x00", 100, 64 * MIB)
        with self.assertRaises(ru.UpdateError):
            ru.check_boot_image(b"", 0, 64 * MIB)
        with self.assertRaises(ru.UpdateError):
            ru.check_boot_image(b"ANDROID!", 64 * MIB + 1, 64 * MIB)

    def test_the_disk_of_boot_a_must_be_the_disk_of_the_running_root(self):
        ru.check_same_disk(DISK, DISK, ROOT_DEVICE)
        with self.assertRaises(ru.UpdateError) as caught:
            ru.check_same_disk("/dev/sda", DISK, ROOT_DEVICE)  # a USB disk with a boot_a of its own
        message = str(caught.exception)
        for word in ("/dev/disk/by-partlabel/boot_a", "partition of /dev/sda", "running / is on " + DISK, ROOT_DEVICE):
            self.assertIn(word, message)
        self.assertNotIn("Nothing was changed", message)  # it also runs after the first writes


class CommandTests(unittest.TestCase):
    def test_snapshot_and_delete(self):
        self.assertEqual(ru.snapshot_command("/t/@revive/root-1", "/t/@revive/root-2"),
                         ["btrfs", "subvolume", "snapshot", "/t/@revive/root-1", "/t/@revive/root-2"])
        self.assertEqual(ru.delete_command("/t/@revive/root-1"), ["btrfs", "subvolume", "delete", "/t/@revive/root-1"])

    def test_the_top_level_is_mounted_from_the_device_that_holds_root_as_subvolid_5(self):
        self.assertEqual(ru.mount_top_command(ROOT_DEVICE, "/run/x"),
                         ["mount", "-t", "btrfs", "-o", "subvolid=5", ROOT_DEVICE, "/run/x"])

    def test_the_binds_in_order(self):
        self.assertEqual(ru.bind_commands("/snap"),
                         [(["mount", "--bind", "/" + sub, "/snap/" + sub], "/snap/" + sub) for sub in SUBDIRS])

    def test_apt_runs_without_prompts_in_the_snapshot(self):
        update, upgrade = ru.apt_commands("/snap")
        self.assertEqual(update[:2], ["chroot", "/snap"])
        self.assertEqual(update[-2:], ["apt-get", "update"])
        self.assertEqual(upgrade[:2], ["chroot", "/snap"])
        self.assertEqual(upgrade[-1], "full-upgrade")
        for command in (update, upgrade):
            self.assertIn("DEBIAN_FRONTEND=noninteractive", command)
            self.assertTrue(any(word.startswith("PATH=") for word in command))
        self.assertIn("-y", upgrade)
        self.assertIn("Dpkg::Options::=--force-confold", upgrade)  # dpkg's own question about changed config files
        self.assertIn("Dpkg::Options::=--force-confdef", upgrade)

    def test_qbootctl_only_reports_and_marks_good(self):
        self.assertEqual(ru.qbootctl_status_command(), ["qbootctl"])
        self.assertEqual(ru.qbootctl_mark_good_command(), ["qbootctl", "-m"])
        # `qbootctl -s` fails on an eMMC phone, and flipping only the attribute bits bricks the boot: no switch uses it
        self.assertFalse(hasattr(ru, "qbootctl_activate_command"))
        self.assertNotRegex((HERE / "revive_update.py").read_text(encoding="utf-8"), r'"qbootctl",\s*"-s"')

    def test_copy_size_flush_and_checksum_commands(self):
        boot_b = "/dev/mmcblk0p25"
        self.assertEqual(ru.copy_command("/x/boot.img", boot_b),
                         ["dd", "if=/x/boot.img", "of=" + boot_b, "bs=1M", "conv=fsync"])
        self.assertEqual(ru.size_command(boot_b), ["blockdev", "--getsize64", boot_b])
        self.assertEqual(ru.flush_command(boot_b), ["blockdev", "--flushbufs", boot_b])
        self.assertEqual(ru.sha256_command(boot_b), ["sha256sum", boot_b])


class RunnerTests(unittest.TestCase):
    # The program's own output is the last line: a Windows python.exe may print a warning of its own to stderr first.
    def test_the_real_runner_captures_output_and_status(self):
        done = ru.run_command([sys.executable, "-c", "print('hi')"], capture=True)
        self.assertEqual(done.returncode, 0)
        self.assertEqual(done.stdout.strip().splitlines()[-1], "hi")
        done = ru.run_command([sys.executable, "-c", "import sys; sys.stderr.write('oops'); sys.exit(3)"], capture=True)
        self.assertEqual(done.returncode, 3)
        self.assertTrue(done.stdout.endswith("oops"), done.stdout)  # stderr comes back with the output

    def test_the_real_runner_gives_the_command_no_stdin(self):
        done = ru.run_command([sys.executable, "-c", "import sys; print(repr(sys.stdin.read()))"], capture=True)
        self.assertEqual(done.stdout.strip().splitlines()[-1], "''")

    def test_a_missing_program_is_an_oserror_for_the_runner_and_a_clean_error_for_updater(self):
        missing = ["revive-update-no-such-program-xyz"]
        with self.assertRaises(OSError):
            ru.run_command(missing)
        updater = ru.Updater(runner=ru.run_command)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.run(missing)
        self.assertIn("cannot run revive-update-no-such-program-xyz", str(caught.exception))
        self.assertEqual(updater.run(missing, check=False).returncode, 127)

    def test_updater_run_checks_the_status(self):
        updater = ru.Updater(runner=lambda argv, capture: ru.Done(5, ""))
        with self.assertRaises(ru.UpdateError) as caught:
            updater.run(["btrfs", "subvolume", "list"])
        self.assertIn("btrfs subvolume list failed (status 5)", str(caught.exception))
        self.assertEqual(updater.run(["x"], check=False).returncode, 5)


# ---------------------------------------------------------------- the commands, against the fake phone

class UpdateTests(PhoneCase):
    def assert_nothing_written(self, phone, table):
        """No partition was written, and the partition table is as it was."""
        self.assertEqual(self.ran(phone, "dd"), [])
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)

    def assert_slots_untouched(self, phone, before):
        self.assertEqual(phone.read_slots(), before)
        self.assertEqual(os.listdir(os.path.join(phone.top, "revive")), ["slots"])  # no temporary file left

    def assert_snapshot_deleted(self, phone, snap, bound=SUBDIRS):
        delete = self.at(phone, ["btrfs", "subvolume", "delete", snap])
        for sub in bound:  # every bind is unmounted before the snapshot is deleted
            self.assertLess(self.at(phone, ["umount", snap + "/" + sub]), delete)
        self.assertFalse(os.path.exists(snap))
        self.assertEqual(phone.mounted, [])
        self.assertEqual(phone.calls[-1], ["umount", phone.top])  # the top level goes last

    def upgrade_calls(self, snap):
        """What upgrade() runs in the snapshot at `snap`."""
        chroot = ["chroot", snap, "env", "PATH=" + ru.SYSTEM_PATH, "DEBIAN_FRONTEND=noninteractive"]
        # each bind is made private at once, before the next one goes under it (/dev before /dev/pts)
        return ([call for sub in SUBDIRS for call in (["mount", "--bind", "/" + sub, snap + "/" + sub],
                                                      ["mount", "--make-private", snap + "/" + sub])]
                + [["chroot", snap, "test", "-e", "/etc/resolv.conf"],
                   chroot + ["apt-get", "update"],
                   chroot + ["apt-get", "-y", "-o", "Dpkg::Options::=--force-confdef",
                             "-o", "Dpkg::Options::=--force-confold", "full-upgrade"],
                   chroot + ["apt-get", "clean"]]
                + [["umount", snap + "/" + sub] for sub in reversed(SUBDIRS)])

    def firmware_calls(self, table, running, copied):
        """What sync_firmware() runs: a checksum of both partitions of every firmware pair, then for each pair in
        `copied` the copy, a flush and a checksum of the copy."""
        other = "b" if running == "a" else "a"
        calls = [["sha256sum", dev(table, "%s_%s" % (base, slot))]
                 for base in PAIRS if base not in ("boot", "system") for slot in "ab"]
        for base in copied:
            source, target = dev(table, "%s_%s" % (base, running)), dev(table, "%s_%s" % (base, other))
            calls += [["dd", "if=" + source, "of=" + target, "bs=1M", "conv=fsync"],
                      ["blockdev", "--flushbufs", target], ["sha256sum", target]]
        return calls

    def test_update_from_a_fresh_flash(self):
        phone = self.phone()
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        self.assertEqual(updater.update(), "root-2")
        top = phone.top
        snap = top + "/@revive/root-2"
        expected = (
            [["mount", "-t", "btrfs", "-o", "subvolid=5", ROOT_DEVICE, top],  # the device that backs /, not a label
             ["mount", "--make-private", top],
             ["btrfs", "subvolume", "snapshot", top + "/@revive/root-1", snap]]
            + self.upgrade_calls(snap)
            + self.firmware_calls(before, "a", ["keymaster", "mdtpsecapp"])  # the two that differ between the slots
            # no boot.img in the new system: a copy of this slot's boot partition
            + [["dd", "if=" + dev(before, "boot_a"), "of=" + dev(before, "boot_b"), "bs=1M", "conv=fsync"],
               expected_sgdisk(before, "b"),
               ["blockdev", "--flushbufs", DISK],
               ["umount", top]])
        self.assertEqual(phone.calls, expected)
        self.assertEqual(phone.table, switched_table(before, "b"))
        self.assertEqual(ru.parity_problems(ru.parse_gpt(phone.disk_head()), "b"), [])
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")
        self.assertTrue(os.path.isdir(snap))
        self.assertEqual(phone.mounted, [])
        self.assertEqual(os.listdir(os.path.join(top, "revive")), ["slots"])
        self.assertEqual(phone.content[dev(before, "keymaster_b")], phone.content[dev(before, "keymaster_a")])
        self.assertEqual(phone.content[dev(before, "system_b")], "system_b")  # Android's system is not touched
        self.assertTrue(any("Restart the phone to finish the update" in line for line in out), out)
        self.assertTrue(any("copying this slot's boot partition" in line for line in out), out)
        self.assertEqual(self.ran(phone, "qbootctl"), [])  # qbootctl -s fails on an eMMC phone: it is not used
        self.assertEqual(err, [])

    def test_update_from_the_other_slot(self):
        phone = self.phone(slot="b", slots="a=root-1\nb=root-2\n", systems=("root-1", "root-2"))
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        self.assertEqual(updater.update(), "root-3")
        snap = phone.top + "/@revive/root-3"
        self.assertIn(["btrfs", "subvolume", "snapshot", phone.top + "/@revive/root-2", snap], phone.calls)
        # the running slot's partitions are the source, the other slot's the target
        self.assertIn(["dd", "if=" + dev(before, "boot_b"), "of=" + dev(before, "boot_a"), "bs=1M", "conv=fsync"],
                      phone.calls)
        self.assertIn(["dd", "if=" + dev(before, "keymaster_b"), "of=" + dev(before, "keymaster_a"), "bs=1M",
                       "conv=fsync"], phone.calls)
        self.assertIn(expected_sgdisk(before, "a"), phone.calls)
        self.assertEqual(phone.table, switched_table(before, "a"))
        self.assertEqual(phone.read_slots(), b"a=root-3\nb=root-2\n")

    def test_firmware_that_is_the_same_in_both_slots_is_not_copied(self):
        phone = self.phone()
        for base in ("keymaster", "mdtpsecapp"):
            phone.content[dev(phone.table, base + "_b")] = phone.content[dev(phone.table, base + "_a")]
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        updater.update()
        self.assertEqual(self.ran(phone, "sha256sum"), self.firmware_calls(before, "a", []))  # looked at, not copied
        self.assertEqual(self.ran(phone, "dd"), [["dd", "if=" + dev(before, "boot_a"), "of=" + dev(before, "boot_b"),
                                                  "bs=1M", "conv=fsync"]])  # only the boot partition is written
        self.assertTrue(any("firmware partitions of both slots are the same" in line for line in out), out)

    def test_a_system_pair_of_another_size_is_not_written_and_does_not_matter(self):
        table = factory_table("a")
        find(table, "system_b")["last"] += 100
        phone = self.phone(table=table)
        updater, out, err = self.updater(phone)
        self.assertEqual(updater.update(), "root-2")

    def test_a_vendor_partition_that_differs_is_copied_like_the_firmware(self):
        # revive mounts vendor_<slot> (the speaker amplifier's firmware): the slot that boots next needs the same one
        phone = self.phone()
        vendor_a, vendor_b = dev(phone.table, "vendor_a"), dev(phone.table, "vendor_b")
        phone.content[vendor_b] = "vendor-older"
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        updater.update()
        copy = ["dd", "if=" + vendor_a, "of=" + vendor_b, "bs=1M", "conv=fsync"]
        at = self.at(phone, copy)
        self.assertEqual(phone.calls[at + 1:at + 3], [["blockdev", "--flushbufs", vendor_b], ["sha256sum", vendor_b]])
        self.assertEqual(phone.content[vendor_b], phone.content[vendor_a])
        boot = ["dd", "if=" + dev(before, "boot_a"), "of=" + dev(before, "boot_b"), "bs=1M", "conv=fsync"]
        self.assertLess(at, self.at(phone, boot))
        self.assertTrue(any("Copying vendor_a to vendor_b" in line for line in out), out)
        self.assertEqual(phone.content[dev(before, "system_b")], "system_b")  # Android's system is still not touched

    def test_the_new_systems_own_boot_image_is_what_gets_written(self):
        phone = self.phone()
        phone.boot_image = b"ANDROID!" + b"\0" * 1000
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        updater.update()
        image = phone.top + "/@revive/root-2/boot/revive/boot.img"
        boot_b = dev(before, "boot_b")
        write = ["dd", "if=" + image, "of=" + boot_b, "bs=1M", "conv=fsync"]
        size = self.at(phone, ["blockdev", "--getsize64", boot_b])
        self.assertLess(size, self.at(phone, write))
        # picked and checked before the firmware is looked at, let alone written
        self.assertLess(size, self.at(phone, self.ran(phone, "sha256sum")[0]))
        self.assertEqual([call for call in self.ran(phone, "dd") if "of=" + boot_b in call], [write])
        self.assertEqual(phone.content[boot_b], "image:" + image)
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")

    def test_a_failed_upgrade_deletes_the_snapshot_and_changes_nothing_else(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[-1] == "full-upgrade", 100))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("full-upgrade failed (status 100)", str(caught.exception))
        snap = phone.top + "/@revive/root-2"
        self.assert_nothing_written(phone, table)
        self.assertEqual(self.ran(phone, "sha256sum"), [])  # the firmware is only looked at after the upgrade
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, snap)
        self.assertIn("Deleted the snapshot root-2; nothing else was changed.", err)
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-1"))

    def test_a_failed_apt_get_update_is_the_same(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[-2:] == ["apt-get", "update"], 100))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.update()
        self.assertEqual([c for c in phone.calls if "full-upgrade" in c], [])
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_no_resolv_conf_in_the_snapshot_stops_before_apt(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[2:] == ["test", "-e", "/etc/resolv.conf"], 1))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("resolv.conf", str(caught.exception))
        self.assertEqual([c for c in phone.calls if "apt-get" in c], [])
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_a_failed_bind_takes_down_the_binds_before_it(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[:3] == ["mount", "--bind", "/dev"], 32))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.update()
        self.assertEqual([c for c in phone.calls if "apt-get" in c], [])
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2", bound=("proc", "sys"))

    def test_a_bind_that_cannot_be_made_private_is_taken_down_again(self):
        phone = self.phone()
        snap = phone.top + "/@revive/root-2"
        phone.fail.append((lambda argv: argv == ["mount", "--make-private", snap + "/sys"], 32))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.update()
        self.assertEqual([c for c in phone.calls if "apt-get" in c], [])
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, snap, bound=("proc", "sys"))  # the /sys bind is unmounted as well

    def test_a_mount_that_will_not_go_keeps_the_snapshot(self):
        phone = self.phone()
        snap = phone.top + "/@revive/root-2"
        phone.fail.append((lambda argv: argv == ["umount", snap + "/sys"], 32))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.MountsBusy) as caught:
            updater.update()
        self.assertIn(snap + "/sys", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])  # deleting would reach into /sys
        self.assertTrue(os.path.isdir(snap))
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assertTrue(any("Leaving the snapshot" in line for line in err), err)

    def test_a_failed_firmware_copy_deletes_the_snapshot_and_stops_before_the_boot_partition(self):
        phone = self.phone()
        target = dev(phone.table, "keymaster_b")
        phone.fail.append((lambda argv: argv[0] == "dd" and argv[2] == "of=" + target, 1))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("dd", str(caught.exception))
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assertEqual([c for c in self.ran(phone, "dd") if "of=" + dev(table, "boot_b") in c], [])
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        # the copy that failed may have written half of keymaster_b: it is named, and nothing that was not started is
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b (slot b, which is not "
                      "the active slot).", err)

    def test_a_firmware_copy_that_does_not_verify_stops_the_update(self):
        phone = self.phone()
        phone.corrupt_copies = True
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("keymaster_b does not match keymaster_a", str(caught.exception))
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assertEqual([c for c in self.ran(phone, "dd") if "of=" + dev(table, "boot_b") in c], [])
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b (slot b, which is not "
                      "the active slot).", err)

    def test_a_failed_boot_partition_write_deletes_the_snapshot(self):
        phone = self.phone()
        boot_b = dev(phone.table, "boot_b")
        phone.fail.append((lambda argv: argv[0] == "dd" and argv[2] == "of=" + boot_b, 1))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("dd", str(caught.exception))
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        # what the message says was written: both firmware copies and the boot partition, but not revive/slots
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b, firmware mdtpsecapp_b, "
                      "boot partition boot_b (slot b, which is not the active slot).", err)

    def test_a_failed_sgdisk_puts_revive_slots_back_and_deletes_the_snapshot(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[0] == "sgdisk", 4))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("sgdisk", str(caught.exception))
        self.assertNotIsInstance(caught.exception, ru.SwitchBroken)  # the table reads back as it was
        self.assertEqual(phone.table, table)
        self.assertEqual(phone.read_slots(), slots)  # it had been rewritten, and is the old file again
        self.assertEqual(os.listdir(os.path.join(phone.top, "revive")), ["slots"])
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        # the message does not say that nothing else was changed: the firmware copies, the boot partition and revive/slots
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b, firmware mdtpsecapp_b, "
                      "boot partition boot_b (slot b, which is not the active slot); revive/slots was rewritten and put "
                      "back as it was.", err)
        self.assertFalse(any("nothing else was changed" in line for line in err), err)

    def test_a_switch_that_does_not_read_back_keeps_everything_and_names_the_recovery(self):
        phone = self.phone()
        phone.sgdisk_effect = "ignored"  # sgdisk says all is well and the table did not change
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.SwitchBroken) as caught:
            updater.update()
        message = str(caught.exception)
        self.assertIn("fastboot flash partition gpt_both0.bin", message)
        self.assertIn("for slot b", message)
        self.assertIn("Nothing is repaired automatically", message)
        snap = phone.top + "/@revive/root-2"
        self.assertTrue(os.path.isdir(snap))  # nobody knows which slot boots now: nothing is deleted
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")  # and revive/slots is not put back
        self.assertEqual(phone.mounted, [])
        self.assertEqual(err, [])

    def test_a_table_that_cannot_be_read_back_is_the_same_failure(self):
        phone = self.phone()
        phone.sgdisk_effect = "garbled"  # the table is written and its header CRC32 is wrong
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.SwitchBroken) as caught:
            updater.update()
        message = str(caught.exception)
        self.assertIn("cannot be read back", message)
        self.assertIn("CRC32", message)
        self.assertIn("gpt_both0.bin", message)
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])

    def test_sgdisk_that_fails_after_writing_is_not_a_failure_when_the_table_reads_back_right(self):
        phone = self.phone()
        phone.sgdisk_effect = "applied-but-fails"
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        self.assertEqual(updater.update(), "root-2")
        self.assertEqual(phone.table, switched_table(before, "b"))
        self.assertTrue(any("reads back as switched" in line for line in err), err)
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))

    def test_a_boot_image_that_is_not_one_is_not_written(self):
        phone = self.phone()
        phone.boot_image = b"this is not a boot image"
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("not a boot image", str(caught.exception))
        self.assert_nothing_written(phone, table)  # checked before the firmware is copied: no dd at all
        self.assertEqual(self.ran(phone, "sha256sum"), [])
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2; nothing else was changed.", err)

    def test_a_boot_image_that_does_not_fit_is_not_written(self):
        phone = self.phone()
        phone.boot_image = b"ANDROID!" + b"\0" * 100
        phone.partition_size = 50
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("does not fit", str(caught.exception))
        self.assert_nothing_written(phone, table)
        self.assertEqual(self.ran(phone, "sha256sum"), [])
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2; nothing else was changed.", err)

    def test_a_symbolic_link_anywhere_in_the_path_of_the_boot_image_is_refused(self):
        for link in ("boot", "boot/revive", "boot/revive/boot.img"):
            phone = self.phone()
            phone.boot_image = b"ANDROID!" + b"\0" * 100  # a good image, behind a link that lstat shows
            phone.boot_image_links = (link,)
            slots, table = phone.read_slots(), copy_table(phone.table)
            updater, out, err = self.updater(phone)
            with self.assertRaises(ru.UpdateError, msg=link) as caught:
                updater.update()
            self.assertIn("/%s of the new system is a symbolic link" % link, str(caught.exception))
            self.assert_nothing_written(phone, table)
            self.assertEqual(self.ran(phone, "sha256sum"), [])
            self.assert_slots_untouched(phone, slots)
            self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_ctrl_c_during_the_upgrade_cleans_up_too(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[-1] == "full-upgrade", KeyboardInterrupt()))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(KeyboardInterrupt):
            updater.update()
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_refused_when_the_other_slot_names_the_running_system(self):
        phone = self.phone(slot="a", slots="a=root-3\nb=root-1\n", systems=("root-1", "root-3"))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-1")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("slot b", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs"), [])  # no snapshot was made
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assertEqual(phone.calls[-1], ["umount", phone.top])
        self.assertEqual(phone.mounted, [])

    def test_refused_without_the_space(self):
        phone = self.phone()
        updater, out, err = self.updater(phone, free=100 * MIB)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("100 MiB", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs"), [])
        self.assertEqual(phone.mounted, [])

    def test_the_threshold_can_be_lowered(self):
        phone = self.phone()
        updater, out, err = self.updater(phone, free=100 * MIB)
        self.assertEqual(updater.update(min_free=50 * MIB), "root-2")

    def test_a_failed_snapshot_deletes_nothing(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[:3] == ["btrfs", "subvolume", "snapshot"], 1))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.update()
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-1"))
        self.assertEqual(phone.mounted, [])

    def test_a_name_that_is_taken_is_not_used_for_the_snapshot(self):
        phone = self.phone()
        os.makedirs(os.path.join(phone.top, "@revive", "root-2"))  # a plain directory; what a link leads to is the same
        planted = os.path.join(phone.top, "@revive", "root-3")
        os.makedirs(planted)
        phone.links.add(phone.key(planted))  # a link: it would lead out of the top level
        updater, out, err = self.updater(phone)
        self.assertEqual(updater.update(), "root-4")
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "snapshot"),
                         [["btrfs", "subvolume", "snapshot", phone.top + "/@revive/root-1", phone.top + "/@revive/root-4"]])
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertTrue(os.path.isdir(planted))

    def test_a_snapshot_path_that_is_already_taken_is_refused(self):
        phone = self.phone()
        phone.links.add(phone.key(os.path.join(phone.top, "@revive", "root-2")))  # appeared since the names were listed
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("already there", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs"), [])
        self.assertEqual(phone.mounted, [])

    def test_a_linked_revive_directory_is_refused(self):
        phone = self.phone()
        phone.links.add(phone.key(os.path.join(phone.top, "@revive")))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("symbolic link", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs"), [])
        self.assertEqual(phone.mounted, [])

    # -- the partition table switch: the signals, and an interrupt at each of the moments it can come

    def test_the_signals_are_held_from_before_sgdisk_until_the_table_is_read_back(self):
        phone = self.phone()
        updater, out, err = self.updater(phone)
        updater.update()
        self.assertEqual(phone.events[phone.events.index("block"):], ["block", "sgdisk", "read", "unblock"])
        self.assertFalse(self.mask.held)

    def test_an_interrupt_that_comes_after_a_good_switch_undoes_nothing(self):
        phone = self.phone()
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, deliver=KeyboardInterrupt())  # held, and raised as the mask comes off
        with self.assertRaises(KeyboardInterrupt):
            updater.update()
        self.assertEqual(phone.table, switched_table(before, "b"))
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")  # not put back: slot b is active and boots root-2
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))  # not deleted
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertTrue(any("slot b is active and boots root-2" in line for line in err), err)
        self.assertEqual(phone.mounted, [])

    def test_an_interrupt_that_comes_after_a_broken_switch_leaves_it_to_the_recovery_message(self):
        phone = self.phone()
        phone.sgdisk_effect = "ignored"
        updater, out, err = self.updater(phone, deliver=KeyboardInterrupt())
        with self.assertRaises(ru.SwitchBroken) as caught:
            updater.update()
        self.assertIn("gpt_both0.bin", str(caught.exception))
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])

    def test_an_interrupt_during_sgdisk_that_changed_nothing_is_read_back_and_then_undone(self):
        phone = self.phone()
        phone.sgdisk_effect = "interrupted"
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(KeyboardInterrupt):
            updater.update()
        self.assertEqual(phone.events[phone.events.index("block"):], ["block", "sgdisk", "read", "unblock"])  # read back
        self.assertEqual(phone.table, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_an_interrupt_during_sgdisk_that_wrote_the_table_is_read_back_and_reported(self):
        phone = self.phone()
        phone.sgdisk_effect = "applied-then-interrupted"
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(KeyboardInterrupt):
            updater.update()
        self.assertEqual(phone.events[phone.events.index("block"):], ["block", "sgdisk", "read", "unblock"])
        self.assertEqual(phone.table, switched_table(before, "b"))
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertTrue(any("slot b is active and boots root-2" in line for line in err), err)

    def test_a_signal_mask_that_cannot_be_set_stops_before_sgdisk_and_undoes_the_update(self):
        class Unsettable(FakeMask):
            def __enter__(self):
                raise OSError("no signal mask")

        phone = self.phone()
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        updater.block_signals = Unsettable(phone.events)
        with self.assertRaises(OSError):
            updater.update()
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_something_unforeseen_after_sgdisk_started_is_reported_as_a_broken_switch(self):
        phone = self.phone()
        # not an interrupt and not a failed command: the flush after sgdisk raises something nobody planned for, while the
        # signals are held and before the table has been read back
        phone.fail.append((lambda argv: argv == ["blockdev", "--flushbufs", DISK], RuntimeError("boom")))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.SwitchBroken) as caught:
            updater.update()
        self.assertIn("it was not read back (boom)", str(caught.exception))
        self.assertIn("gpt_both0.bin", str(caught.exception))
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-2"))  # nobody knows which slot boots: nothing is undone
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])
        self.assertFalse(self.mask.held)

    # -- the check that the switch makes again once the other slot has been written to

    def when_the_boot_partition_is_written(self, phone, updater, change):
        """Calls `change()` as soon as the boot partition of the other slot has been written: the phone changing under the
        update, between the checks it made at the start and the ones the switch makes again."""
        boot_b = dev(phone.table, "boot_b")
        self.after(updater, lambda argv: argv[0] == "dd" and argv[2] == "of=" + boot_b, change)

    def test_a_table_that_changes_after_the_writes_is_refused_without_saying_that_nothing_was_changed(self):
        phone = self.phone()
        slots = phone.read_slots()
        updater, out, err = self.updater(phone)
        self.when_the_boot_partition_is_written(phone, updater,
                                                lambda: find(phone.table, "boot_a").update(guid=INACTIVE_GUID))
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        message = str(caught.exception)
        self.assertNotIsInstance(caught.exception, ru.SwitchBroken)
        self.assertIn("boot_a has type GUID " + INACTIVE_GUID, message)
        self.assertNotIn("Nothing was changed", message)  # the firmware, the boot partition and revive/slots were written
        self.assertIn("The partition table was not changed", message)
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assert_slots_untouched(phone, slots)  # rewritten, and put back
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b, firmware mdtpsecapp_b, "
                      "boot partition boot_b (slot b, which is not the active slot); revive/slots was rewritten and put "
                      "back as it was.", err)

    def test_a_boot_a_that_moves_to_another_disk_after_the_writes_is_refused_unread(self):
        phone = self.phone()
        slots = phone.read_slots()
        boot_a = dev(phone.table, "boot_a")
        updater, out, err = self.updater(phone)
        # a USB disk with a GPT of its own that carries a boot_a is plugged in meanwhile
        self.when_the_boot_partition_is_written(phone, updater,
                                                lambda: phone.relocated.update({boot_a: ("/dev/sda", 6)}))
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        message = str(caught.exception)
        self.assertIn("leads to a partition of /dev/sda", message)
        self.assertNotIn("Nothing was changed", message)
        self.assertEqual(phone.events, ["read"])  # the phone's own table at the start, and no other since
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    # -- revive/slots: announced once written, and put back (or not) by what is on the disk

    def test_the_new_slots_line_is_announced_once_the_file_says_so(self):
        phone = self.phone()
        updater, out, err = self.updater(phone)
        seen = []
        updater.out = lambda text: seen.append((text, phone.read_slots()))
        updater.update()
        found = [slots for text, slots in seen if text == "Slot b now boots root-2"]
        self.assertEqual(found, [b"a=root-1\nb=root-2\n"])  # not before the new file is in place

    def test_a_slots_file_that_cannot_be_written_is_not_announced_and_not_written_again(self):
        phone = self.phone()
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with mock.patch.object(ru, "write_atomic", side_effect=OSError(28, "No space left on device")) as write:
            with self.assertRaises(OSError):
                updater.update()
        self.assertEqual(write.call_count, 1)  # the file is as it was: abandon has nothing to put back
        self.assertFalse(any("now boots" in line for line in out), out)
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b, firmware mdtpsecapp_b, "
                      "boot partition boot_b (slot b, which is not the active slot); revive/slots was not rewritten.", err)
        self.assertFalse(any("put back" in line for line in err), err)

    def test_a_slots_write_that_fails_after_the_rename_is_found_on_the_disk_and_put_back(self):
        phone = self.phone()
        slots = phone.read_slots()
        updater, out, err = self.updater(phone)
        real, written = ru.write_atomic, []

        def renamed_then_failed(path, data):
            written.append(data)
            real(path, data)
            if len(written) == 1:
                raise OSError(5, "I/O error")  # the sync of the directory, after the new file is in place

        with mock.patch.object(ru, "write_atomic", side_effect=renamed_then_failed):
            with self.assertRaises(OSError):
                updater.update()
        self.assertEqual(written, [b"a=root-1\nb=root-2\n", slots])  # the new file, then the old one put back
        self.assertFalse(any("now boots" in line for line in out), out)  # the write did not return
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2. Written, and not undone: firmware keymaster_b, firmware mdtpsecapp_b, "
                      "boot partition boot_b (slot b, which is not the active slot); revive/slots was rewritten and put "
                      "back as it was.", err)

    def test_a_slots_file_that_cannot_be_read_is_put_back_all_the_same(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[0] == "sgdisk", 4))
        slots = phone.read_slots()
        updater, out, err = self.updater(phone)
        with mock.patch.object(ru, "read_optional", side_effect=OSError(5, "I/O error")):
            with self.assertRaises(ru.UpdateError):
                updater.update()
        self.assertTrue(any("cannot read revive/slots to see whether it was rewritten" in line for line in err), err)
        self.assert_slots_untouched(phone, slots)  # cannot tell, so the old file is written again
        self.assertFalse(any("revive/slots was rewritten" in line for line in err), err)  # cannot tell: no claim
        self.assertTrue(any("revive/slots could not be read back and was written again as it was before the update" in line
                            for line in err), err)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_a_slots_file_that_cannot_be_read_is_left_alone_when_no_write_was_begun(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[-1] == "full-upgrade", 100))
        slots, table = phone.read_slots(), copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with mock.patch.object(ru, "read_optional", side_effect=OSError(5, "I/O error")), \
                mock.patch.object(ru, "write_atomic") as write:
            with self.assertRaises(ru.UpdateError):
                updater.update()
        write.assert_not_called()  # the update never began to write it: nothing is put back and nothing is claimed
        self.assert_nothing_written(phone, table)
        self.assert_slots_untouched(phone, slots)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")
        self.assertIn("Deleted the snapshot root-2; nothing else was changed.", err)
        self.assertFalse(any("revive/slots" in line for line in err), err)

    def test_a_slots_file_that_did_not_exist_is_removed_again(self):
        phone = self.phone(slots=None)  # no revive/slots: both slots boot root-1
        phone.fail.append((lambda argv: argv[0] == "sgdisk", 4))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.update()
        self.assertFalse(os.path.exists(phone.slots_path()))
        self.assertEqual(os.listdir(os.path.join(phone.top, "revive")), [])
        self.assertTrue(any("revive/slots was rewritten and put back as it was" in line for line in err), err)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")

    def test_a_slots_file_that_never_existed_is_left_alone_when_the_write_fails(self):
        phone = self.phone(slots=None)
        updater, out, err = self.updater(phone)
        with mock.patch.object(ru, "write_atomic", side_effect=OSError(28, "No space left on device")):
            with self.assertRaises(OSError):
                updater.update()
        self.assertFalse(os.path.exists(phone.slots_path()))
        self.assertFalse(any("cannot put revive/slots back" in line for line in err), err)  # there is nothing to unlink
        self.assertTrue(any("revive/slots was not rewritten" in line for line in err), err)
        self.assert_snapshot_deleted(phone, phone.top + "/@revive/root-2")


class RefusalTests(PhoneCase):
    """What update checks before it changes anything: it stops at once, and not one command has been run."""

    def refuses(self, phone, message, running="root-1", **kwargs):
        updater, out, err = self.updater(phone, running=running, **kwargs)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn(message, str(caught.exception))
        self.assertEqual(phone.calls, [])
        return str(caught.exception)

    def test_a_switch_that_no_restart_has_followed(self):
        # booted slot b, and the table says slot a, and says it right: an update (or a rollback) that is still waiting for
        # its restart. Another update would start from a table that is not the running slot's.
        phone = self.phone(slot="b", table=factory_table("a"))
        text = self.refuses(phone, "restart first, or rollback to cancel")
        self.assertIn("slot a is already the active slot", text)
        self.assertIn("Nothing was changed", text)

    def test_a_table_that_names_the_other_slot_and_is_not_right_for_it_either(self):
        table = factory_table("a")
        find(table, "boot_a")["guid"] = INACTIVE_GUID  # the bits say a, the type GUID of boot_a does not
        text = self.refuses(self.phone(slot="b", table=table), "boot_a has type GUID " + INACTIVE_GUID)
        self.assertIn("its boot attributes name slot a, this is slot b", text)
        self.assertIn("Nothing was changed", text)

    def test_the_vendor_pair_must_match_in_size_too(self):
        table = factory_table("a")
        find(table, "vendor_b")["last"] += 100  # vendor is copied like the firmware pairs
        self.refuses(self.phone(table=table), "vendor_a and vendor_b differ in size")

    def test_attribute_bits_alone_do_not_make_a_slot(self):
        table = factory_table("a")
        # what flipping only the boot attributes leaves (the failed manual switch on the Mi A2): slot b has the active
        # bit and the priority, but boot_b and system_b still have the inactive GUID and boot_a the real one
        find(table, "boot_b")["attributes"], find(table, "boot_a")["attributes"] = 0x7F << 48, 1 << 49
        text = self.refuses(self.phone(slot="b", table=table), "boot_b has type GUID " + INACTIVE_GUID)
        self.assertIn("system_b has type GUID " + INACTIVE_GUID, text)
        self.assertIn("boot_a has type GUID " + BOOT_GUID, text)

    def test_a_pair_that_differs_in_size(self):
        table = factory_table("a")
        find(table, "modem_b")["last"] -= 8
        self.refuses(self.phone(table=table), "modem_a and modem_b differ in size")

    def test_the_boot_pair_must_match_in_size_too(self):
        table = factory_table("a")
        find(table, "boot_a")["last"] += 1
        self.refuses(self.phone(table=table), "boot_a and boot_b differ in size")

    def test_no_slot_suffix_on_the_kernel_command_line(self):
        self.refuses(self.phone(), "androidboot.slot_suffix", cmdline="console=tty0 loglevel=5\n")

    def test_a_partition_table_that_does_not_check_out(self):
        phone = self.phone()
        phone.damaged_head = True
        self.refuses(phone, "CRC32")

    def test_a_table_without_the_other_boot_partition(self):
        table = factory_table("a")
        table[table.index(find(table, "boot_b"))] = None
        self.refuses(self.phone(table=table), "there is no partition boot_b")

    def test_boot_a_is_not_where_sysfs_says(self):
        phone = self.phone()
        phone.relocated[dev(phone.table, "boot_a")] = (DISK, 99)
        self.refuses(phone, "does not have boot_a as partition 99")

    def test_a_label_that_leads_to_another_partition(self):
        phone = self.phone()
        phone.relocated[dev(phone.table, "boot_b")] = ("/dev/sda", 25)
        self.refuses(phone, "is not partition 25 of /dev/mmcblk0")

    def test_a_boot_a_on_another_disk_than_the_running_root_is_refused_unread(self):
        # a partition label names nothing by itself: a USB disk with a GPT of its own can carry a boot_a, and by-partlabel
        # may lead to it. The disk that holds the running / is the anchor, and the other disk is not even read.
        phone = self.phone()
        phone.relocated[dev(phone.table, "boot_a")] = ("/dev/sda", 6)
        text = self.refuses(phone, "leads to a partition of /dev/sda")
        self.assertIn("the running / is on %s (%s)" % (DISK, ROOT_DEVICE), text)
        self.assertEqual(phone.events, [])  # its partition table was neither read nor written

    def test_a_running_root_on_another_disk_than_boot_a_is_refused_the_same_way(self):
        phone = self.phone()
        phone.relocated[ROOT_DEVICE] = ("/dev/sda", 2)
        text = self.refuses(phone, "the running / is on /dev/sda (%s)" % ROOT_DEVICE)
        self.assertIn("leads to a partition of %s" % DISK, text)
        self.assertEqual(phone.events, [])

    def test_a_root_device_that_sysfs_cannot_place_is_refused(self):
        phone = self.phone()
        phone.relocated[ROOT_DEVICE] = ru.UpdateError("cannot tell which disk %s is a partition of: no sysfs" % ROOT_DEVICE)
        self.refuses(phone, "cannot tell which disk %s is a partition of" % ROOT_DEVICE)
        self.assertEqual(phone.events, [])


class RollbackTests(PhoneCase):
    def two_systems(self, **kwargs):
        """A phone that was updated and restarted: slot b runs root-2, slot a still has root-1."""
        return self.phone(slot="b", slots="a=root-1\nb=root-2\n", systems=("root-1", "root-2"), **kwargs)

    def test_makes_the_other_slot_active(self):
        phone = self.two_systems()
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        updater.rollback()
        self.assertEqual(self.ran(phone, "sgdisk"), [expected_sgdisk(before, "a")])
        self.assertEqual(phone.table, switched_table(before, "a"))
        self.assertEqual(ru.parity_problems(ru.parse_gpt(phone.disk_head()), "a"), [])
        self.assertEqual(self.ran(phone, "qbootctl"), [])  # qbootctl -s fails on an eMMC phone: it is not used
        self.assertEqual(self.ran(phone, "dd"), [])  # nothing is copied on a rollback
        self.assertEqual(phone.read_slots(), b"a=root-1\nb=root-2\n")
        self.assertEqual(phone.mounted, [])
        self.assertTrue(any("root-1" in line and "Restart" in line for line in out), out)

    def test_refuses_when_the_other_slots_system_is_gone(self):
        phone = self.phone(slot="b", slots="a=root-1\nb=root-2\n", systems=("root-2",))
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        with self.assertRaises(ru.UpdateError):
            updater.rollback()
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, before)
        self.assertEqual(phone.mounted, [])

    def test_refuses_when_both_slots_boot_the_same_system(self):
        phone = self.phone()
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.rollback()
        self.assertIn("same system", str(caught.exception))
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, before)

    def test_a_pending_switch_is_cancelled(self):
        # slot b runs root-2 and the table already says slot a, and says it right: an update or a rollback that no restart
        # has followed. There is nothing to go back to: the running slot becomes the active one again.
        phone = self.two_systems(table=factory_table("a"))
        updater, out, err = self.updater(phone, running="root-2")
        updater.rollback()
        self.assertEqual(self.ran(phone, "sgdisk"), [expected_sgdisk(factory_table("a"), "b")])
        self.assertEqual(phone.table, switched_table(factory_table("a"), "b"))
        self.assertEqual(ru.parity_problems(ru.parse_gpt(phone.disk_head()), "b"), [])
        self.assertEqual(self.ran(phone, "dd"), [])
        self.assertEqual(self.ran(phone, "mount"), [])  # no top level to look at: nothing to check but the table
        self.assertTrue(any("Cancelled" in line and "slot b" in line for line in out), out)

    def test_a_table_that_is_not_what_either_slot_needs_is_refused(self):
        table = factory_table("a")
        find(table, "boot_b")["attributes"], find(table, "boot_a")["attributes"] = 0x7F << 48, 1 << 49  # bits only
        phone = self.two_systems(table=table)
        updater, out, err = self.updater(phone, running="root-2")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.rollback()
        self.assertIn("partition table", str(caught.exception))
        self.assertIn("boot_b has type GUID " + INACTIVE_GUID, str(caught.exception))
        self.assertIn("Nothing was changed", str(caught.exception))
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(phone.table, table)
        self.assertEqual(phone.mounted, [])

    def test_a_failed_sgdisk_changes_nothing(self):
        phone = self.two_systems()
        phone.fail.append((lambda argv: argv[0] == "sgdisk", 4))
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.rollback()
        self.assertNotIsInstance(caught.exception, ru.SwitchBroken)
        self.assertEqual(phone.table, before)
        self.assertEqual(phone.mounted, [])

    def test_a_switch_that_does_not_read_back_names_the_recovery(self):
        phone = self.two_systems()
        phone.sgdisk_effect = "ignored"
        updater, out, err = self.updater(phone, running="root-2")
        with self.assertRaises(ru.SwitchBroken) as caught:
            updater.rollback()
        self.assertIn("fastboot flash partition gpt_both0.bin", str(caught.exception))
        self.assertIn("for slot a", str(caught.exception))

    def test_update_restart_mark_good_and_rollback(self):
        phone = self.phone()  # a fresh flash, running slot a
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-1")
        self.assertEqual(updater.update(), "root-2")
        self.assertEqual(ru.active_slot(ru.parse_gpt(phone.disk_head())), "b")
        phone.slot = "b"  # the restart: the bootloader boots slot b, and the initramfs mounts root-2
        updater, out, err = self.updater(phone, running="root-2")
        updater.mark_good()
        self.assertEqual(self.ran(phone, "qbootctl", "-m"), [["qbootctl", "-m"]])
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"), [])  # slot a still names root-1
        updater.rollback()
        table = ru.parse_gpt(phone.disk_head())
        self.assertEqual(ru.active_slot(table), "a")
        self.assertEqual(ru.parity_problems(table, "a"), [])
        # the type GUIDs are where the factory had them
        self.assertEqual([(p["name"], p["guid"]) for p in phone.table if p],
                         [(p["name"], p["guid"]) for p in before if p])

    def test_update_then_rollback_before_the_restart_cancels_the_update(self):
        phone = self.phone()  # a fresh flash, running slot a
        updater, out, err = self.updater(phone, running="root-1")
        self.assertEqual(updater.update(), "root-2")
        # no restart yet: still slot a, with the table saying b. update refuses, status says what is pending, and
        # rollback cancels the switch instead of switching to a slot that is not running
        updater, out, err = self.updater(phone, running="root-1")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.update()
        self.assertIn("restart first, or rollback to cancel", str(caught.exception))
        updater.status()
        self.assertTrue(any("slot b is active, restart to boot it" in line for line in out), out)
        updater.rollback()
        table = ru.parse_gpt(phone.disk_head())
        self.assertEqual(ru.active_slot(table), "a")
        self.assertEqual(ru.parity_problems(table, "a"), [])
        self.assertEqual(ru.table_state(table, "a").kind, "ok")

    def test_refuses_a_boot_a_on_another_disk_than_the_running_root(self):
        phone = self.two_systems()
        phone.relocated[dev(phone.table, "boot_a")] = ("/dev/sda", 6)
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.rollback()
        self.assertIn("leads to a partition of /dev/sda", str(caught.exception))
        self.assertEqual((phone.calls, phone.events, phone.table), ([], [], before))  # nothing run, nothing read

    def test_a_table_that_changes_before_the_switch_is_refused_and_nothing_was_changed(self):
        # a rollback writes nothing before the switch, so the refusal of the check that the switch starts with says so
        phone = self.two_systems()
        before = copy_table(phone.table)
        updater, out, err = self.updater(phone, running="root-2")
        self.after(updater, lambda argv: argv == ["umount", phone.top],
                   lambda: find(phone.table, "boot_b").update(guid=INACTIVE_GUID))
        with self.assertRaises(ru.UpdateError) as caught:
            updater.rollback()
        message = str(caught.exception)
        self.assertIn("boot_b has type GUID " + INACTIVE_GUID, message)
        self.assertIn("Nothing was changed", message)
        self.assertEqual(self.ran(phone, "sgdisk"), [])
        self.assertEqual(find(phone.table, "boot_a"), find(before, "boot_a"))


class MarkGoodTests(PhoneCase):
    def test_marks_first_and_then_deletes_the_old_systems(self):
        phone = self.phone(slot="a", slots="a=root-3\nb=root-2\n", systems=("root-1", "root-2", "root-3"))
        updater, out, err = self.updater(phone, running="root-3")
        updater.mark_good()
        self.assertEqual(phone.calls[0], ["qbootctl", "-m"])
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"),
                         [["btrfs", "subvolume", "delete", phone.top + "/@revive/root-1"]])
        self.assertEqual(sorted(os.listdir(os.path.join(phone.top, "@revive"))), ["root-2", "root-3"])
        self.assertEqual(phone.calls[-1], ["umount", phone.top])
        self.assertEqual(phone.mounted, [])

    def test_nothing_to_delete_after_an_update(self):
        phone = self.phone(slot="b", slots="a=root-1\nb=root-2\n", systems=("root-1", "root-2"))
        updater, out, err = self.updater(phone, running="root-2")
        updater.mark_good()
        self.assertEqual(phone.calls[0], ["qbootctl", "-m"])
        self.assertEqual(self.ran(phone, "btrfs"), [])

    def test_a_failing_qbootctl_stops_before_anything_else(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv == ["qbootctl", "-m"], 1))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError):
            updater.mark_good()
        self.assertEqual(phone.calls, [["qbootctl", "-m"]])

    def test_the_slot_is_marked_even_when_the_cleanup_cannot_start(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[:2] == ["mount", "-t"], 32))
        updater, out, err = self.updater(phone)
        with self.assertRaises(ru.UpdateError) as caught:
            updater.mark_good()
        self.assertIn("marked successful", str(caught.exception))
        self.assertEqual(phone.calls[0], ["qbootctl", "-m"])

    def test_a_failed_delete_is_reported_after_the_mark(self):
        phone = self.phone(slot="a", slots="a=root-3\nb=root-2\n", systems=("root-1", "root-2", "root-3"))
        phone.fail.append((lambda argv: argv[:3] == ["btrfs", "subvolume", "delete"], 1))
        updater, out, err = self.updater(phone, running="root-3")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.mark_good()
        self.assertIn("marked successful", str(caught.exception))
        self.assertEqual(phone.calls[0], ["qbootctl", "-m"])
        self.assertTrue(os.path.isdir(phone.top + "/@revive/root-1"))
        self.assertEqual(phone.mounted, [])

    def test_deletes_nothing_when_it_cannot_tell_which_system_is_running(self):
        phone = self.phone(slot="a", slots="a=root-3\nb=root-2\n", systems=("root-1", "root-2", "root-3"))
        updater, out, err = self.updater(phone, running=None)
        with self.assertRaises(ru.UpdateError):
            updater.mark_good()
        self.assertEqual(phone.calls, [["qbootctl", "-m"]])

    def test_only_real_subvolumes_are_deleted(self):
        # root-1 is the only old subvolume. root-2 is a plain directory (no inode number 256); root-0 and root-3 are
        # symbolic links (lstat shows them as such, and what they lead to is never looked at)
        phone = self.phone(slot="a", slots="a=root-6\nb=root-5\n", systems=("root-1", "root-5", "root-6"))
        base = os.path.join(phone.top, "@revive")
        os.makedirs(os.path.join(base, "root-2"))
        for name in ("root-0", "root-3"):
            os.makedirs(os.path.join(base, name))
            phone.links.add(phone.key(os.path.join(base, name)))
        updater, out, err = self.updater(phone, running="root-6")
        updater.mark_good()
        self.assertEqual(self.ran(phone, "btrfs", "subvolume", "delete"),
                         [["btrfs", "subvolume", "delete", phone.top + "/@revive/root-1"]])
        self.assertEqual(sorted(os.listdir(base)), ["root-0", "root-2", "root-3", "root-5", "root-6"])

    def test_a_linked_revive_directory_is_not_followed(self):
        phone = self.phone(slot="a", slots="a=root-3\nb=root-2\n", systems=("root-1", "root-2", "root-3"))
        phone.links.add(phone.key(os.path.join(phone.top, "@revive")))
        updater, out, err = self.updater(phone, running="root-3")
        with self.assertRaises(ru.UpdateError) as caught:
            updater.mark_good()
        self.assertIn("marked successful", str(caught.exception))
        self.assertIn("symbolic link", str(caught.exception))
        self.assertEqual(self.ran(phone, "btrfs"), [])
        self.assertEqual(phone.calls[0], ["qbootctl", "-m"])


class StatusTests(PhoneCase):
    def test_lists_the_slots_the_partition_table_and_qbootctls_flags(self):
        phone = self.phone(slot="a", slots="a=root-1\nb=root-2\n", systems=("root-1", "root-2"))
        updater, out, err = self.updater(phone, running="root-1")
        updater.status()
        self.assertEqual(out[:7], ["Current slot: a", "Running system: root-1", "Slot a: root-1 (this boot)",
                                   "Slot b: root-2", "Systems on disk: root-1, root-2",
                                   "Partition table: ok: slot a is the active slot of /dev/mmcblk0", "qbootctl:"])
        self.assertIn("  Current slot: _a", out)
        self.assertTrue(any("Successful" in line for line in out[7:]), out)
        self.assertEqual(phone.mounted, [])
        self.assertEqual(self.ran(phone, "sgdisk"), [])  # status only looks

    def test_a_switch_that_no_restart_has_followed_is_not_a_fault(self):
        phone = self.phone(slot="b", table=factory_table("a"))  # booted slot b, the table says a, and says it right
        updater, out, err = self.updater(phone)
        updater.status()
        line = next(line for line in out if line.startswith("Partition table:"))
        self.assertIn("slot a is active, restart to boot it", line)
        self.assertNotIn("NOT", line)
        self.assertNotIn("refuse", line)

    def test_reports_a_partition_table_that_is_not_what_either_slot_needs(self):
        table = factory_table("a")
        find(table, "boot_b")["attributes"], find(table, "boot_a")["attributes"] = 0x7F << 48, 1 << 49  # bits only
        phone = self.phone(slot="b", table=table)
        updater, out, err = self.updater(phone)
        updater.status()
        line = next(line for line in out if line.startswith("Partition table:"))
        self.assertIn("NOT as the bootloader needs it for slot b", line)
        self.assertIn("boot_b has type GUID " + INACTIVE_GUID, line)
        self.assertIn("update and rollback refuse", line)

    def test_reports_a_partition_table_it_cannot_read(self):
        phone = self.phone()
        phone.damaged_head = True
        updater, out, err = self.updater(phone)
        updater.status()
        line = next(line for line in out if line.startswith("Partition table:"))
        self.assertIn("cannot be read", line)
        self.assertIn("CRC32", line)

    def test_says_when_a_slots_system_is_missing(self):
        phone = self.phone(slot="b", slots="a=root-1\nb=root-9\n", systems=("root-1",))
        updater, out, err = self.updater(phone, running="root-1")
        updater.status()
        self.assertIn("Slot b: root-9 (this boot, missing)", out)

    def test_works_without_qbootctl(self):
        phone = self.phone()
        phone.fail.append((lambda argv: argv[0] == "qbootctl", OSError("no such file")))
        updater, out, err = self.updater(phone)
        updater.status()
        self.assertEqual(out[0], "Current slot: a")  # from the kernel command line, not from qbootctl
        self.assertIn("Slot a: root-1 (this boot)", out)
        self.assertTrue(any("cannot run qbootctl" in line for line in out), out)

    def test_without_a_slot_suffix_there_is_no_current_slot(self):
        phone = self.phone()
        updater, out, err = self.updater(phone, cmdline="console=tty0 loglevel=5\n")
        updater.status()
        self.assertEqual(out[0], "Current slot: unknown")
        self.assertIn("Partition table: not checked (this boot has no slot)", out)

    def test_reports_a_boot_a_on_another_disk_than_the_running_root(self):
        phone = self.phone()
        phone.relocated[dev(phone.table, "boot_a")] = ("/dev/sda", 6)
        updater, out, err = self.updater(phone)
        updater.status()
        line = next(line for line in out if line.startswith("Partition table:"))
        self.assertIn("cannot be read", line)
        self.assertIn("leads to a partition of /dev/sda", line)
        self.assertEqual(phone.events, [])  # the other disk's partition table was not read


# ---------------------------------------------------------------- command line

class Stub:
    """Stands in for Updater: records what main() asked for."""

    def __init__(self, error=None):
        self.calls = []
        self.error = error

    def _call(self, *what):
        self.calls.append(what)
        if self.error:
            raise self.error

    def status(self):
        self._call("status")

    def update(self, min_free):
        self._call("update", min_free)

    def rollback(self):
        self._call("rollback")

    def mark_good(self):
        self._call("mark-good")


class CommandLineTests(unittest.TestCase):
    def run_main(self, argv, stub=None, euid=0, namespace=None):
        stub = stub or Stub()
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            code = ru.main(argv, updater=stub, geteuid=lambda: euid, namespace=namespace)
        return code, stub, err.getvalue()

    def test_each_command_is_dispatched(self):
        for argv, call in ((["status"], ("status",)), (["update"], ("update", 512 * MIB)),
                           (["rollback"], ("rollback",)), (["mark-good"], ("mark-good",))):
            code, stub, err = self.run_main(argv)
            self.assertEqual((code, stub.calls, err), (0, [call], ""), argv)

    def test_the_free_space_threshold_is_an_option(self):
        code, stub, err = self.run_main(["update", "--min-free-mib", "100"])
        self.assertEqual((code, stub.calls), (0, [("update", 100 * MIB)]))

    def test_it_needs_root(self):
        code, stub, err = self.run_main(["mark-good"], euid=1000)
        self.assertEqual((code, stub.calls), (1, []))
        self.assertIn("run it as root", err)

    def test_an_error_is_one_line_and_status_1(self):
        code, stub, err = self.run_main(["update"], Stub(ru.UpdateError("boom")))
        self.assertEqual((code, err), (1, "revive-update: boom\n"))
        code, stub, err = self.run_main(["update"], Stub(PermissionError("no write")))
        self.assertEqual(code, 1)
        self.assertIn("no write", err)

    def test_ctrl_c(self):
        code, stub, err = self.run_main(["update"], Stub(KeyboardInterrupt()))
        self.assertEqual(code, 130)

    def test_usage_errors(self):
        for argv in ([], ["frobnicate"], ["update", "--min-free-mib", "-1"], ["update", "--min-free-mib", "x"]):
            with self.assertRaises(SystemExit) as caught, contextlib.redirect_stderr(io.StringIO()):
                ru.main(argv, updater=Stub(), geteuid=lambda: 0)
            self.assertEqual(caught.exception.code, 2, argv)

    def test_the_private_mount_namespace_is_entered_before_the_command_runs(self):
        stub = Stub()
        code, stub, err = self.run_main(["update", "--min-free-mib", "100"], stub,
                                        namespace=lambda args: stub.calls.append(("namespace", args)))
        self.assertEqual((code, err), (0, ""))
        self.assertEqual(stub.calls, [("namespace", ["update", "--min-free-mib", "100"]), ("update", 100 * MIB)])

    def test_a_namespace_that_cannot_be_entered_stops_everything(self):
        def refuse(args):
            raise ru.UpdateError("cannot start a private mount namespace (unshare): nope")

        code, stub, err = self.run_main(["status"], namespace=refuse)
        self.assertEqual((code, stub.calls), (1, []))
        self.assertIn("private mount namespace", err)

    def test_usage_errors_and_a_missing_root_come_before_the_namespace(self):
        entered = []
        for argv in (["--help"], ["frobnicate"], ["update", "--min-free-mib", "-1"]):
            with self.assertRaises(SystemExit), contextlib.redirect_stdout(io.StringIO()), \
                    contextlib.redirect_stderr(io.StringIO()):
                ru.main(argv, updater=Stub(), geteuid=lambda: 0, namespace=entered.append)
        code, stub, err = self.run_main(["status"], euid=1000, namespace=entered.append)
        self.assertEqual((code, entered), (1, []))

    def test_a_real_run_enters_the_namespace_by_itself(self):
        # no updater and no namespace passed in: main() goes for the real thing, before a single command is run
        entered = []

        def enter(args):
            entered.append(args)
            raise ru.UpdateError("stop here")

        with mock.patch.object(ru, "enter_private_namespace", enter), contextlib.redirect_stderr(io.StringIO()):
            code = ru.main(["status"], geteuid=lambda: 0)
        self.assertEqual((code, entered), (1, [["status"]]))


class Exec(Exception):
    """What a fake execvpe raises: the real one does not return."""

    def __init__(self, file, argv, env):
        Exception.__init__(self, file)
        self.file, self.argv, self.env = file, argv, env


def fake_exec(file, argv, env):
    raise Exec(file, argv, env)


class NamespaceTests(unittest.TestCase):
    """The program runs in a mount namespace of its own: it re-executes itself under unshare, once."""

    def test_the_command_that_re_executes_the_program(self):
        argv, env = ru.private_namespace_command({"PATH": "/usr/bin"}, "/usr/bin/python3", "/usr/sbin/revive-update",
                                                 ["update", "--min-free-mib", "100"])
        self.assertEqual(argv, ["unshare", "--mount", "--propagation", "private", "/usr/bin/python3",
                                "/usr/sbin/revive-update", "update", "--min-free-mib", "100"])
        self.assertNotIn("--fork", argv)  # the same process: the signals sent to it still reach it
        self.assertEqual(env, {"PATH": "/usr/bin", ru.NAMESPACE_MARKER: "1"})

    def test_the_environment_that_is_passed_in_is_not_changed(self):
        environ = {"PATH": "/usr/bin"}
        ru.private_namespace_command(environ, "python3", "revive-update", [])
        self.assertEqual(environ, {"PATH": "/usr/bin"})

    def test_nothing_to_do_inside_the_namespace(self):
        found = ru.private_namespace_command({ru.NAMESPACE_MARKER: "1"}, "python3", "revive-update", ["status"])
        self.assertIsNone(found)

    def test_entering_executes_unshare_with_the_marker(self):
        with self.assertRaises(Exec) as caught:
            ru.enter_private_namespace(["rollback"], environ={"HOME": "/root"}, execvpe=fake_exec)
        found = caught.exception
        self.assertEqual(found.file, "unshare")
        self.assertEqual(found.argv[:4], ["unshare", "--mount", "--propagation", "private"])
        self.assertEqual(found.argv[-2:], [os.path.abspath(sys.argv[0]), "rollback"])  # the program, as it was started
        self.assertEqual(found.env, {"HOME": "/root", ru.NAMESPACE_MARKER: "1"})

    def test_the_second_run_finds_the_marker_of_the_first_and_goes_on(self):
        with self.assertRaises(Exec) as caught:
            ru.enter_private_namespace(["status"], environ={}, execvpe=fake_exec)
        ru.enter_private_namespace(["status"], environ=caught.exception.env, execvpe=fake_exec)  # returns, no Exec

    def test_a_missing_unshare_stops_the_program(self):
        def missing(file, argv, env):
            raise FileNotFoundError(2, "No such file or directory")

        with self.assertRaises(ru.UpdateError) as caught:
            ru.enter_private_namespace(["status"], environ={}, execvpe=missing)
        self.assertIn("private mount namespace", str(caught.exception))
        self.assertIn("unshare", str(caught.exception))


POSIX_MASK = hasattr(signal, "pthread_sigmask") and hasattr(signal, "SIGHUP")


@unittest.skipUnless(POSIX_MASK, "needs a POSIX signal mask")
class SignalMaskTests(unittest.TestCase):
    """The real signals_blocked (the tests of the switch itself use a fake of it)."""

    def blocked(self):
        return set(signal.pthread_sigmask(signal.SIG_BLOCK, []))  # asking changes nothing

    def test_the_signals_are_held_inside_and_released_after(self):
        held = {getattr(signal, name) for name in ru.HELD_SIGNALS}
        before = self.blocked()
        with ru.signals_blocked():
            self.assertTrue(held <= self.blocked())
        self.assertEqual(self.blocked(), before)

    def test_a_signal_that_comes_meanwhile_arrives_after(self):
        got = []
        old = signal.signal(signal.SIGHUP, lambda number, frame: got.append(number))
        self.addCleanup(signal.signal, signal.SIGHUP, signal.SIG_DFL if old is None else old)
        with ru.signals_blocked():
            os.kill(os.getpid(), signal.SIGHUP)
            self.assertEqual(got, [])
        self.assertEqual(got, [signal.SIGHUP])

    def test_the_mask_is_restored_when_the_block_fails(self):
        before = self.blocked()
        with self.assertRaises(ZeroDivisionError):
            with ru.signals_blocked():
                1 / 0
        self.assertEqual(self.blocked(), before)

    def test_a_program_started_inside_inherits_the_mask(self):
        # so Ctrl-C cannot cut sgdisk off in the middle of a write
        code = "import signal; print(int(signal.SIGINT in signal.pthread_sigmask(signal.SIG_BLOCK, [])))"
        with ru.signals_blocked():
            done = subprocess.run([sys.executable, "-c", code], stdout=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.stdout.strip(), "1")


class TerminateCleanlyTests(unittest.TestCase):
    """SIGTERM and SIGHUP end the program through its cleanup, except a signal that was ignored when the program started:
    `nohup revive-update update` leaves SIGHUP ignored on purpose, and a handler would end the update at the very hangup
    that nohup is there to survive. (Windows has only SIGTERM of the two.)"""

    NAMES = [name for name in ("SIGTERM", "SIGHUP") if hasattr(signal, name)]

    def setUp(self):
        for name in self.NAMES:  # whatever the test runner had comes back
            number = getattr(signal, name)
            old = signal.getsignal(number)
            self.addCleanup(signal.signal, number, signal.SIG_DFL if old is None else old)

    def test_a_signal_that_is_ignored_stays_ignored(self):
        for name in self.NAMES:
            number = getattr(signal, name)
            signal.signal(number, signal.SIG_IGN)  # what nohup leaves behind
            with ru.terminate_cleanly():
                self.assertIs(signal.getsignal(number), signal.SIG_IGN, name)  # inside, where a handler would be
            self.assertIs(signal.getsignal(number), signal.SIG_IGN, name)

    def test_the_others_end_the_program_through_the_cleanup_and_are_put_back(self):
        for name in self.NAMES:
            signal.signal(getattr(signal, name), signal.SIG_DFL)
        with ru.terminate_cleanly():
            for name in self.NAMES:
                number = getattr(signal, name)
                handler = signal.getsignal(number)
                self.assertTrue(callable(handler), name)
                with self.assertRaises(SystemExit) as caught:
                    handler(number, None)
                self.assertEqual(caught.exception.code, 128 + number, name)
        for name in self.NAMES:
            self.assertIs(signal.getsignal(getattr(signal, name)), signal.SIG_DFL, name)

    @unittest.skipUnless(hasattr(signal, "SIGHUP"), "needs SIGHUP")
    def test_under_nohup_the_hangup_is_ignored_and_the_terminate_signal_is_not(self):
        signal.signal(signal.SIGHUP, signal.SIG_IGN)
        signal.signal(signal.SIGTERM, signal.SIG_DFL)
        with ru.terminate_cleanly():
            self.assertIs(signal.getsignal(signal.SIGHUP), signal.SIG_IGN)
            self.assertTrue(callable(signal.getsignal(signal.SIGTERM)))
        self.assertIs(signal.getsignal(signal.SIGHUP), signal.SIG_IGN)
        self.assertIs(signal.getsignal(signal.SIGTERM), signal.SIG_DFL)


class LauncherTests(unittest.TestCase):
    def test_the_launcher_runs_the_program(self):
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        done = subprocess.run([sys.executable, str(HERE / "revive-update"), "--help"], env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("usage: revive-update", done.stdout)
        for command in ("status", "update", "rollback", "mark-good"):
            self.assertIn(command, done.stdout)

    def test_the_launcher_starts_with_the_python_shebang(self):
        self.assertEqual((HERE / "revive-update").read_bytes().splitlines()[0], b"#!/usr/bin/python3")


# ---------------------------------------------------------------- build.sh, the unit, CI

class BuildTests(unittest.TestCase):
    def setUp(self):
        system = REPO / "rootfs" / "etc" / "systemd" / "system"
        self.build = (REPO / "build.sh").read_text(encoding="utf-8")
        self.unit = (system / "revive-boot-ok.service").read_text(encoding="utf-8")
        self.timer = (system / "revive-boot-ok.timer").read_text(encoding="utf-8")

    def enabled(self):
        """The unit names on the `systemctl enable` line of build.sh."""
        return re.search(r"(?m)^\s*systemctl enable ([^\n]*)$", self.build).group(1).split()

    def test_the_unit_marks_the_slot_if_the_shell_is_up(self):
        lines = self.unit.splitlines()
        for line in ("Type=oneshot", "After=revive-shell.service", "ExecStart=/usr/sbin/revive-update mark-good"):
            self.assertIn(line, lines)
        self.assertIn("ExecStartPre=/usr/bin/systemctl is-active --quiet revive-shell.service", lines)
        self.assertIn('"$1/usr/sbin/revive-update"', self.build)  # the symlink the unit runs

    def test_the_unit_does_not_start_the_shell_it_waits_for(self):
        # the timer starts it a minute after boot. Requires= would start a shell that systemd had given up on, and the
        # is-active check after it would then pass: Requisite= fails the unit at once instead
        lines = self.unit.splitlines()
        self.assertIn("Requisite=revive-shell.service", lines)
        for line in ("Requires=revive-shell.service", "Wants=revive-shell.service", "BindsTo=revive-shell.service"):
            self.assertNotIn(line, lines)

    def test_the_unit_does_not_hold_up_the_boot(self):
        self.assertNotIn("sleep", self.unit)  # a service that sleeps holds multi-user.target for as long as it sleeps
        self.assertNotIn("[Install]", self.unit)  # nothing but the timer starts it
        self.assertNotIn("multi-user.target", self.unit)

    def test_the_timer_starts_the_unit_a_minute_after_boot(self):
        lines = self.timer.splitlines()
        for line in ("[Timer]", "OnBootSec=60", "AccuracySec=1s", "[Install]", "WantedBy=timers.target"):
            self.assertIn(line, lines)
        self.assertNotIn("Unit=", self.timer)  # the service of the same name

    def test_the_unit_and_the_timer_only_run_where_qbootctl_is(self):
        for text, section in ((self.unit, "[Service]"), (self.timer, "[Timer]")):
            lines = text.splitlines()
            self.assertIn("ConditionPathExists=/usr/bin/qbootctl", lines)
            self.assertLess(lines.index("ConditionPathExists=/usr/bin/qbootctl"), lines.index(section))

    def test_build_sh_enables_the_timer_and_not_the_service(self):
        words = self.enabled()
        self.assertIn("revive-boot-ok.timer", words)
        for word in ("revive-boot-ok", "revive-boot-ok.service"):
            self.assertNotIn(word, words)

    def test_build_sh_masks_the_qbootctl_unit_that_would_mark_every_boot_good(self):
        # Debian's qbootctl package ships qbootctl.service (WantedBy=multi-user.target, ExecStart=/usr/bin/qbootctl -m): it
        # marks every boot successful, so a slot that does not work would never fall back. The Mi A2 enables it among its
        # SERVICES, so the mask comes after the enable. Marking is revive-boot-ok's job alone.
        self.assertRegex(self.build, r"(?m)^\s*systemctl mask qbootctl\.service\b")
        self.assertLess(self.build.index("systemctl enable "), self.build.index("systemctl mask qbootctl.service"))

    def test_every_image_has_what_revive_update_runs(self):
        include = re.search(r"--include=(\S+)", self.build).group(1).split(",")
        for package in ("python3", "btrfs-progs", "gdisk", "ca-certificates"):  # gdisk is the package of sgdisk
            self.assertIn(package, include)

    def test_the_install_is_a_hook_of_its_own(self):
        self.assertIn('--customize-hook="SRC=\\"$SRC\\"; $UPDATE_INSTALL"', self.build)
        self.assertRegex(self.build, r"UPDATE_INSTALL='[^']*'")

    def test_ci_runs_these_tests(self):
        ci = (REPO / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
        self.assertIn("tools/update/test_revive_update.py", ci)


@unittest.skipIf(os.name == "nt", "build.sh's install commands are POSIX shell")
class InstallHookTests(unittest.TestCase):
    """The install commands of build.sh, run into a temporary root."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="revive-root-"))
        self.addCleanup(shutil.rmtree, str(self.root), True)

    def test_install_and_run_through_the_symlink(self):
        text = (REPO / "build.sh").read_text(encoding="utf-8")
        found = re.search(r"UPDATE_INSTALL='([^']*)'", text)
        self.assertIsNotNone(found, "build.sh has no UPDATE_INSTALL")
        subprocess.run(["sh", "-c", 'SRC="%s"; %s' % (REPO, found.group(1)), "sh", str(self.root)], check=True)
        lib = self.root / "usr" / "lib" / "revive" / "update"
        self.assertEqual(sorted(os.listdir(str(lib))), ["revive-update", "revive_update.py"])
        for name in os.listdir(str(lib)):
            data = (lib / name).read_bytes()
            self.assertNotIn(b"\r", data)
            self.assertEqual(data, (HERE / name).read_bytes().replace(b"\r", b""))
        self.assertEqual(os.stat(str(lib / "revive-update")).st_mode & 0o777, 0o755)
        self.assertEqual(os.stat(str(lib / "revive_update.py")).st_mode & 0o777, 0o644)
        link = self.root / "usr" / "sbin" / "revive-update"
        self.assertTrue(link.is_symlink())
        self.assertEqual(os.readlink(str(link)), "../lib/revive/update/revive-update")
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        done = subprocess.run([sys.executable, str(link), "--help"], cwd=str(self.root), env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 0, done.stderr)  # revive_update.py found next to the real file
        self.assertIn("usage: revive-update", done.stdout)


if __name__ == "__main__":
    unittest.main()
