#!/usr/bin/python3
"""revive-update: update the phone from itself, and go back to the old system when an update goes wrong.

    revive-update status
    revive-update update [--min-free-mib MIB]
    revive-update rollback
    revive-update mark-good

Run it as root. The design is docs/UPDATES.md: the phone has two boot slots (a and b) and two systems, btrfs
subvolumes @revive/root-<n> on the filesystem that holds `/`; the file revive/slots on the top level of that filesystem
says which subvolume each slot boots. `update` upgrades a snapshot of the running system and only then makes the other
slot the one the bootloader boots; `mark-good` tells the bootloader that this boot worked; `rollback` makes the other
slot the active one again.

The slot switch is done on the GPT, the way Qualcomm's bootloader (ABL) does it: ABL keeps the active slot in the
partition type GUIDs as well as in the boot attributes, so changing only the attributes (all that `qbootctl -s` does,
and it fails on an eMMC phone anyway) leaves a table that ABL refuses to boot.

The whole program runs in a mount namespace of its own: it re-executes itself under `unshare --mount --propagation private`
before it mounts anything, so the top level of the filesystem and the binds into the snapshot are seen by no other process
and go away when it exits. The switch itself holds SIGINT, SIGTERM and SIGHUP from just before sgdisk until the table has
been read back. Once sgdisk has started nothing more is undone, except when sgdisk failed and the table reads back as it
was: that is undone like any failure before it (the snapshot deleted, revive/slots put back).

Python 3 standard library only. This is the program; `revive-update` next to it is a tiny launcher that imports it.
What decides things (the slots file, the partition table, the next name, what to prune, the command lists) is plain
functions; every command goes through one runner, so tools/update/test_revive_update.py needs no root, no btrfs, no
sgdisk and no qbootctl.
"""
import argparse
import contextlib
import os
import posixpath
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from collections import namedtuple

SLOTS = ("a", "b")
SYSTEMS_DIR = "@revive"  # on the top level: the systems, one subvolume root-<n> each
SLOTS_FILE = "revive/slots"  # on the top level: "a=root-3" and "b=root-4"
DEFAULT_SYSTEM = "root-1"  # what the initramfs boots for a slot that has no usable line
PARTLABEL_DIR = "/dev/disk/by-partlabel"
CMDLINE = "/proc/cmdline"
BOOT_IMAGE = "boot/revive/boot.img"  # inside a system: the boot image that goes with it (the kernel package, phase 3)
BOOT_MAGIC = b"ANDROID!"
MIB = 1024 * 1024
MIN_FREE_MIB = 512
RUN_DIR = "/run"
SYSTEM_PATH = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
BINDS = ("/proc", "/sys", "/dev", "/dev/pts", "/run")  # the host's, bound into the snapshot in this order
NAME_RE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9._-]*$")  # what the initramfs accepts, and no leading '-'
ROOT_RE = re.compile(r"^root-([0-9]+)$")
RUNNING_RE = re.compile(r"^/%s/([A-Za-z0-9_][A-Za-z0-9._-]*)$" % re.escape(SYSTEMS_DIR))
SLOT_SUFFIX_RE = re.compile(r"(?:^|\s)androidboot\.slot_suffix=_?([ab])(?=\s|$)")
SHA256_RE = re.compile(r"^([0-9a-f]{64})[ \t]", re.IGNORECASE | re.MULTILINE)

# The partition table (UEFI GPT). The bootloader (ABL) refuses to boot ("Device Error") unless boot_<active> has
# GUID_BOOT and system_<active> has GUID_SYSTEM; the factory table gives every partition of the inactive slot
# GUID_INACTIVE, and ABL's own set_active swaps the type GUIDs of the two partitions of every _a/_b pair. Measured on the
# Mi A2 (docs/UPDATES.md): flipping only the boot attributes bricks the boot.
GPT_SIGNATURE = b"EFI PART"
GPT_HEADER = struct.Struct("<8sIIIIQQQQ16sQIII")  # signature, revision, header size, header CRC32, reserved, this LBA,
#   backup LBA, first and last usable LBA, disk GUID, entry array LBA, entry count, entry size, entry array CRC32
GPT_READ_BYTES = MIB  # the primary header (LBA 1) and its entry array (from LBA 2) lie within the first MiB
GPT_MAX_ENTRIES = 4096
GUID_BOOT = "20117F86-E985-4357-B9EE-374BC1D8487D"
GUID_SYSTEM = "97D7B011-54DA-4835-B3C4-917AD6E73D74"
GUID_INACTIVE = "77036CD4-03D5-42BB-8ED1-37E5A88BAA34"
# Attribute bits (of the 64 bits of a GPT entry) that the bootloader and qbootctl use on the boot partitions.
BIT_PRIORITY = 48  # bits 48-49: the slot with the higher priority boots first
BIT_ACTIVE = 50  # also set on every other partition of the active slot
NEW_BOOT_SET = (48, 49, 50, 51, 52, 53)  # boot_<new>: priority 3, active, retry count 7 (bits 51-53)
NEW_BOOT_CLEAR = (54, 55)  # ... not successful (54), bootable (55 clear)
OLD_BOOT_CLEAR = (50, 48)  # boot_<old>: not active, and priority 3 -> 2 ...
OLD_BOOT_SET = (49,)  # ... (the other bits stay as they were)
SYNC_SKIP = ("boot", "system")  # the pairs whose contents are not copied between the slots: boot is written with the new
#   boot image, system is Android's and revive does not use it. vendor is copied like the firmware pairs: revive mounts
#   vendor_<slot> (the speaker amplifier's firmware, qcom-firmware), so the slot that boots next needs the same one
NOT_WRITTEN = ("system",)  # the pairs that are never written (boot is, with the new boot image)
RECOVERY = "fastboot flash partition gpt_both0.bin"
BTRFS_SUBVOLUME_INO = 256  # the inode number of the root directory of every btrfs subvolume, and of nothing else
NAMESPACE_MARKER = "REVIVE_UPDATE_PRIVATE_MOUNTS"  # set in the environment of the program re-executed under unshare
HELD_SIGNALS = ("SIGINT", "SIGTERM", "SIGHUP")  # held from just before sgdisk until the table has been read back

Done = namedtuple("Done", "returncode stdout")


class UpdateError(Exception):
    """A user-facing error: printed without a traceback, exit status 1."""


class MountsBusy(UpdateError):
    """A mount inside the snapshot would not go away. The snapshot has to stay: deleting it would reach through the
    bind mounts into the running system."""


class SwitchBroken(UpdateError):
    """The slot switch wrote the partition table and it does not read back as the bootloader needs it. Nothing more is
    changed (no snapshot deleted, no file put back) and nothing is repaired: the message names the recovery."""


# ---------------------------------------------------------------- decisions (pure functions)

def join(*parts):
    """Paths in commands always use '/', so the command lists read the same on every host the tests run on."""
    return posixpath.join(*parts)


def valid_name(name):
    return bool(NAME_RE.match(name or ""))


def root_number(name):
    """12 for 'root-12'; None for any other name."""
    found = ROOT_RE.match(name or "")
    return int(found.group(1)) if found else None


def other_slot(slot):
    if slot not in SLOTS:
        raise UpdateError("not a slot: %r (the slots are a and b)" % (slot,))
    return SLOTS[1 - SLOTS.index(slot)]


def parse_slots(text):
    """{'a': 'root-1', 'b': 'root-4'} from the text of revive/slots, read the way the initramfs reads it: the first
    `a=` line gives slot a (spaces and CRs dropped), every other line is ignored. A slot with no line, or an empty
    one, is not in the result (the initramfs boots root-1 for it). A name the initramfs would refuse raises
    UpdateError: better to refuse than to guess."""
    slots, seen = {}, set()
    for line in text.split("\n"):
        slot, equals, name = line.replace("\r", "").partition("=")
        if not equals or slot not in SLOTS or slot in seen:
            continue
        seen.add(slot)
        name = name.replace(" ", "")
        if not name:
            continue
        if not valid_name(name):
            raise UpdateError("revive/slots: bad subvolume name %r for slot %s" % (name, slot))
        slots[slot] = name
    return slots


def effective_slots(slots):
    """Both slots with the system the initramfs boots for them: the named one, else root-1."""
    return {slot: slots.get(slot, DEFAULT_SYSTEM) for slot in SLOTS}


def format_slots(slots):
    """The text of revive/slots for {'a': ..., 'b': ...}: one line per slot, LF line ends."""
    for slot in SLOTS:
        if not valid_name(slots.get(slot)):
            raise UpdateError("not a system name: %r (slot %s)" % (slots.get(slot), slot))
    return "".join("%s=%s\n" % (slot, slots[slot]) for slot in SLOTS)


def next_root_name(existing, slots):
    """'root-<n+1>', n being the highest number among the systems that exist and the ones revive/slots names, so a name
    is never used twice while anything may still point at it. Numbers compare as numbers: root-10 is after root-9."""
    numbers = [n for n in map(root_number, list(existing) + list(slots.values())) if n is not None]
    return "root-%d" % (max(numbers, default=0) + 1)


def prune_candidates(existing, slots, running):
    """The systems `mark-good` deletes, oldest first: root-<n> that neither slot names. Never the running system (a
    wrong slots file must not cost the system that is running), and nothing as new as the newest one a slot names: an
    update that is still being made has a higher number than both slots, so it is safe from a mark-good that runs
    meanwhile."""
    named = [n for n in map(root_number, slots.values()) if n is not None]
    newest = max(named, default=0)
    keep = set(slots.values()) | {running}
    old = [name for name in existing
           if root_number(name) is not None and root_number(name) < newest and name not in keep]
    return sorted(old, key=root_number)


def root_mount(mountinfo):
    """(root, fstype, source, options) of the last `/` line of the text of /proc/self/mountinfo (a later mount covers an
    earlier one); None when there is none."""
    found = None
    for line in mountinfo.splitlines():
        fields = line.split()
        if len(fields) < 7 or fields[4] != "/" or "-" not in fields[6:]:
            continue
        sep = fields.index("-", 6)  # id parent major:minor root mountpoint options [optional...] - fstype source super
        rest = fields[sep + 1:] + ["", "", ""]
        found = (fields[3], rest[0], rest[1], rest[2])
    return found


def parse_running_system(mountinfo):
    """The system the running `/` is ('root-2'), from the text of /proc/self/mountinfo; None when `/` is not a
    subvolume of @revive/. The last line for `/` counts (a later mount covers an earlier one)."""
    found = root_mount(mountinfo)
    if found is None:
        return None
    root, _fstype, _source, options = found
    paths = [root] + ["/" + o[len("subvol="):].lstrip("/") for o in options.split(",") if o.startswith("subvol=")]
    for path in paths:
        matched = RUNNING_RE.match(path)
        if matched:
            return matched.group(1)
    return None


def parse_root_device(mountinfo):
    """The device that holds the running `/` ('/dev/mmcblk0p21'), from the text of /proc/self/mountinfo; None when `/`
    is not a btrfs filesystem on a device node under /dev. The top level is mounted from this device: no label to
    mistake, no path to guess."""
    found = root_mount(mountinfo)
    if found is None:
        return None
    _root, fstype, source, _options = found
    return source if fstype == "btrfs" and source.startswith("/dev/") else None


def parse_slot_suffix(cmdline):
    """'a' from `androidboot.slot_suffix=_a` on the kernel command line the bootloader gave this boot; None when there
    is none."""
    found = SLOT_SUFFIX_RE.search(cmdline)
    return found.group(1) if found else None


def parse_sha256(text):
    """The checksum (lower case hex) in the output of sha256sum; None when there is none."""
    found = SHA256_RE.search(text)
    return found.group(1).lower() if found else None


def parse_size(text):
    try:
        size = int(text.strip())
    except ValueError:
        raise UpdateError("not a size: %r" % text.strip()[:40])
    if size <= 0:
        raise UpdateError("not a size: %r" % text.strip()[:40])
    return size


def check_update(slots, current, running, existing, free, min_free):
    """Raise UpdateError unless `update` may start. `slots` has both letters (effective_slots). The running system must
    be the one this slot boots, so that rewriting the other slot's line cannot leave the running system unnamed (and
    so a later mark-good cannot delete it). Two slots that boot the same system (a fresh flash) are fine."""
    other = other_slot(current)
    if running is None:
        raise UpdateError("the running system is not a subvolume of %s/ (see `findmnt /`): revive-update needs the "
                          "btrfs layout of docs/UPDATES.md" % SYSTEMS_DIR)
    if slots[current] != running:
        if slots[other] == running:
            raise UpdateError("this is slot %s, but the running system (%s) is the one slot %s boots, and slot %s boots "
                              "%s: updating now would leave nothing that names the running system. Restart the phone, "
                              "or fix revive/slots" % (current, running, other, current, slots[current]))
        raise UpdateError("revive/slots says slot %s boots %s, but the running system is %s. Restart the phone, or fix "
                          "revive/slots" % (current, slots[current], running))
    if running not in existing:
        raise UpdateError("%s/%s is not on the top level of the filesystem" % (SYSTEMS_DIR, running))
    if free < min_free:
        raise UpdateError("only %d MiB are free and an update needs %d MiB (--min-free-mib changes that). Free some "
                          "space (apt-get clean), or, if the userdata partition is bigger than the filesystem, grow "
                          "it: btrfs filesystem resize max /" % (free // MIB, min_free // MIB))


def check_rollback(slots, current, running, existing):
    """Raise UpdateError unless the other slot has a system to go back to, and a different one from this."""
    other = other_slot(current)
    name = slots[other]
    if name not in existing:
        raise UpdateError("slot %s boots %s, but there is no %s/%s: nothing to roll back to"
                          % (other, name, SYSTEMS_DIR, name))
    if name == running:
        raise UpdateError("slot %s boots the same system as this one (%s): nothing to roll back to" % (other, name))


def check_boot_image(head, size, partition_size):
    """Raise UpdateError unless a boot image file (its first bytes, its size) is one that fits the partition."""
    if head != BOOT_MAGIC:
        raise UpdateError("/%s is not a boot image (no ANDROID! header); not writing it" % BOOT_IMAGE)
    if size > partition_size:
        raise UpdateError("/%s is %d bytes and does not fit the boot partition (%d bytes)"
                          % (BOOT_IMAGE, size, partition_size))


def check_same_disk(boot_disk, root_disk, root_device):
    """Raise UpdateError unless the disk that the label boot_a leads to (`boot_disk`) is the disk that holds the running `/`
    (`root_disk`, the disk of `root_device`, which backs it). A partition label names nothing by itself: a USB disk with a
    GPT of its own can carry a partition called boot_a, and udev links one of the two. The running root is the anchor, so
    that sgdisk and dd are only ever pointed at the disk the phone runs from. This says nothing about what was or was not
    changed: it also runs at the checks that come after the first writes."""
    if boot_disk != root_disk:
        raise UpdateError("%s/boot_a leads to a partition of %s, but the running / is on %s (%s): not reading or "
                          "writing the partition table of a disk that / is not on"
                          % (PARTLABEL_DIR, boot_disk, root_disk, root_device))


# ---------------------------------------------------------------- the partition table (pure functions)

GptEntry = namedtuple("GptEntry", "number name type_guid attributes first_lba last_lba")
Pair = namedtuple("Pair", "base a b")  # the partitions <base>_a and <base>_b of the table


def parse_gpt(data, sector=512):
    """The partitions of the primary GPT in `data`, the bytes of a disk from LBA 0 on (enough of them to hold the header
    at LBA 1 and its entry array): a list of GptEntry(number, name, type_guid, attributes, first_lba, last_lba) in table
    order, empty entries left out. `number` is the entry's place in the table counted from 1: the partition number the
    kernel and sgdisk use. The signature and both CRC32s are checked; a table that does not check out is refused, never
    guessed at."""
    if len(data) < 2 * sector:
        raise UpdateError("GPT: only %d bytes of the disk were read, not even the header" % len(data))
    (signature, _revision, header_size, header_crc, _reserved, current_lba, _backup_lba, _first_usable, _last_usable,
     _disk_guid, entries_lba, count, entry_size, entries_crc) = GPT_HEADER.unpack_from(data, sector)
    if signature != GPT_SIGNATURE:
        raise UpdateError("GPT: no 'EFI PART' signature at LBA 1")
    if not GPT_HEADER.size <= header_size <= sector:
        raise UpdateError("GPT: bad header size %d" % header_size)
    header = bytes(data[sector:sector + header_size])
    if zlib.crc32(header[:16] + b"\0\0\0\0" + header[20:]) & 0xFFFFFFFF != header_crc:
        raise UpdateError("GPT: the CRC32 of the header does not match")
    if current_lba != 1:
        raise UpdateError("GPT: the header at LBA 1 says it is at LBA %d" % current_lba)
    if not 0 < count <= GPT_MAX_ENTRIES or entry_size < 128 or entry_size % 8:
        raise UpdateError("GPT: bad entry array (%d entries of %d bytes)" % (count, entry_size))
    start = entries_lba * sector
    table = bytes(data[start:start + count * entry_size])
    if entries_lba < 2 or len(table) != count * entry_size:
        raise UpdateError("GPT: the entry array (LBA %d) is not within the %d bytes read" % (entries_lba, len(data)))
    if zlib.crc32(table) & 0xFFFFFFFF != entries_crc:
        raise UpdateError("GPT: the CRC32 of the entry array does not match")
    entries = []
    for index in range(count):
        raw = table[index * entry_size:(index + 1) * entry_size]
        if not any(raw[:16]):  # a type GUID of zeros: an empty slot
            continue
        first_lba, last_lba, attributes = struct.unpack_from("<QQQ", raw, 32)
        name = raw[56:128].decode("utf-16-le", "replace").split("\0", 1)[0]
        entries.append(GptEntry(index + 1, name, str(uuid.UUID(bytes_le=raw[:16])).upper(), attributes,
                                first_lba, last_lba))
    return entries


def partition_sectors(entry):
    return entry.last_lba - entry.first_lba + 1


def slot_pairs(entries):
    """[Pair(base, a, b)] for every partition named <base>_a that has a <base>_b partner (19 on the Mi A2), in table order
    of the a side. Two partitions with the same _a or _b name make the table ambiguous: UpdateError."""
    by_name = {}
    for entry in entries:
        if entry.name.endswith(("_a", "_b")) and entry.name in by_name:
            raise UpdateError("GPT: two partitions are named %s" % entry.name)
        by_name[entry.name] = entry
    return [Pair(entry.name[:-2], entry, by_name[entry.name[:-2] + "_b"]) for entry in entries
            if entry.name.endswith("_a") and len(entry.name) > 2 and entry.name[:-2] + "_b" in by_name]


def attribute_bit(attributes, bit):
    return bool((attributes >> bit) & 1)


def active_slot(entries):
    """The slot the bootloader boots, from the boot partitions: the one with the active bit (50) set, the higher priority
    (bits 48-49) deciding when both have it. None when neither is active, or two are with the same priority."""
    by_name = {entry.name: entry for entry in entries}
    active = []
    for slot in SLOTS:
        entry = by_name.get("boot_" + slot)
        if entry is not None and attribute_bit(entry.attributes, BIT_ACTIVE):
            active.append(((entry.attributes >> BIT_PRIORITY) & 3, slot))
    active.sort(reverse=True)
    if not active or (len(active) > 1 and active[0][0] == active[1][0]):
        return None
    return active[0][1]


def parity_problems(entries, running):
    """What is wrong, for a phone that runs slot `running`, with the slot bookkeeping of the partition table: a list of
    sentences, empty when the table is as the bootloader leaves it. Qualcomm's ABL keeps the active slot in the partition
    type GUIDs as well as in the attribute bits: boot_<running> and system_<running> must have their real GUIDs,
    boot_<other> the GUID of an inactive slot, and the boot partitions' active bit and priority must name the running
    slot too."""
    other = other_slot(running)
    by_name = {entry.name: entry for entry in entries}
    problems = []
    active = active_slot(entries)
    if active != running:
        problems.append("the active bit and priority of the boot partitions say %s, but this is slot %s"
                        % ("slot " + active if active else "no clear slot", running))
    for name, guid in (("boot_" + running, GUID_BOOT), ("system_" + running, GUID_SYSTEM),
                       ("boot_" + other, GUID_INACTIVE)):
        entry = by_name.get(name)
        if entry is None:
            problems.append("there is no partition %s" % name)
        elif entry.type_guid != guid:
            problems.append("%s has type GUID %s where the bootloader wants %s" % (name, entry.type_guid, guid))
    return problems


def check_pair_sizes(pairs):
    """Raise UpdateError when the two partitions of a pair that is written differ in size. (boot is written whole and the
    firmware pairs, vendor included, are copied whole; system is never written.)"""
    for pair in pairs:
        if pair.base not in NOT_WRITTEN and partition_sectors(pair.a) != partition_sectors(pair.b):
            raise UpdateError("%s_a and %s_b differ in size (%d and %d sectors): not copying between them"
                              % (pair.base, pair.base, partition_sectors(pair.a), partition_sectors(pair.b)))


def firmware_copies(pairs, digests, running):
    """[(source, target)] partition entries, one for every firmware pair (all but boot and system; vendor is one) whose two
    partitions have different sha256 (`digests` maps a partition's name to its checksum): the running slot's partition
    and the other slot's, which gets overwritten."""
    other_slot(running)
    copies = []
    for pair in pairs:
        if pair.base in SYNC_SKIP:
            continue
        source, target = (pair.a, pair.b) if running == "a" else (pair.b, pair.a)
        if digests[source.name] != digests[target.name]:
            copies.append((source, target))
    return copies


def sgdisk_command(disk, entries, new):
    """The one sgdisk command that makes slot `new` the bootloader's active slot, the way ABL's own set_active does it:
    the type GUIDs of the two partitions of every pair swap places; boot_<new> becomes priority 3, active, retry count 7,
    not successful, bootable (bits 48-53 set, 54 and 55 clear); boot_<old> becomes priority 2 and not active (bits 50
    and 48 clear, 49 set); and the active bit (50) is set on every other partition of the new slot and cleared on every
    other partition of the old one. Changing only the attribute bits would leave a table that ABL refuses to boot."""
    old = other_slot(new)
    by_name = {entry.name: entry for entry in entries}
    boot_new, boot_old = by_name.get("boot_" + new), by_name.get("boot_" + old)
    if boot_new is None or boot_old is None:
        raise UpdateError("the partition table has no boot_a and boot_b")
    argv = ["sgdisk"]
    for pair in slot_pairs(entries):
        argv += ["-t", "%d:%s" % (pair.a.number, pair.b.type_guid), "-t", "%d:%s" % (pair.b.number, pair.a.type_guid)]
    for bit in NEW_BOOT_SET:
        argv += ["-A", "%d:set:%d" % (boot_new.number, bit)]
    for bit in NEW_BOOT_CLEAR:
        argv += ["-A", "%d:clear:%d" % (boot_new.number, bit)]
    for bit in OLD_BOOT_CLEAR:
        argv += ["-A", "%d:clear:%d" % (boot_old.number, bit)]
    for bit in OLD_BOOT_SET:
        argv += ["-A", "%d:set:%d" % (boot_old.number, bit)]
    for entry in entries:
        if entry.number in (boot_new.number, boot_old.number):
            continue
        if entry.name.endswith("_" + new):
            argv += ["-A", "%d:set:%d" % (entry.number, BIT_ACTIVE)]
        elif entry.name.endswith("_" + old):
            argv += ["-A", "%d:clear:%d" % (entry.number, BIT_ACTIVE)]
    return argv + [disk]


def broken_switch_message(disk, new, problems, failure=None):
    """The error for a slot switch that left the partition table in a state nobody can vouch for."""
    return ("the partition table of %s does not read back as the bootloader needs it for slot %s%s: %s. The phone may "
            "not boot. Nothing is repaired automatically: restore the table with `%s` from the official ROM"
            % (disk, new, " (sgdisk failed: %s)" % failure if failure is not None else "", problems, RECOVERY))


# ---------------------------------------------------------------- more decisions (pure functions)

TableState = namedtuple("TableState", "kind slot problems")  # kind: "ok", "pending" or "broken" (table_state)
SwitchOutcome = namedtuple("SwitchOutcome", "kind message error")  # kind: "started", "switched", "unchanged", "broken"
STARTED_MESSAGE = ("sgdisk was started and the partition table was not read back, so it may have been written. If the phone "
                   "does not boot, restore the table with `%s` from the official ROM" % RECOVERY)


def reason(error):
    """The words of an exception for a message: its text, or its type when it has none (a KeyboardInterrupt has none)."""
    return str(error) or type(error).__name__


def table_state(entries, running):
    """How the partition table stands for a phone that runs slot `running`, as TableState(kind, slot, problems):
      ok       the table is as the bootloader leaves it for the running slot;
      pending  it is as it should be for the OTHER slot: a switch (update, or rollback) was made and the phone has not
               restarted since, so that slot boots next (a rollback now cancels the switch);
      broken   neither. `slot` is the slot the boot attributes name (the running one when they name none, or two alike) and
               `problems` what is wrong for that slot: the check of parity_problems, made for whichever slot the attributes
               name, because that is the slot the bootloader will try."""
    other_slot(running)
    named = active_slot(entries) or running
    problems = parity_problems(entries, named)
    if problems:
        return TableState("broken", named, problems)
    return TableState("ok" if named == running else "pending", named, [])


def broken_table_message(state, running):
    """The refusal for a table that is neither as the bootloader leaves it for the running slot nor as it should be for the
    other one (a TableState of kind "broken")."""
    context = ("" if state.slot == running
               else " (its boot attributes name slot %s, this is slot %s)" % (state.slot, running))
    return ("the partition table is not as the bootloader needs it for slot %s%s: %s. Nothing was changed (`revive-update "
            "status` shows this check, docs/UPDATES.md says what it looks for)"
            % (state.slot, context, "; ".join(state.problems)))


def pending_message(slot):
    """The refusal of `update` while a switch is pending (a TableState of kind "pending")."""
    return ("slot %s is already the active slot: a switch was made and the phone has not restarted since. Nothing was "
            "changed: restart first, or rollback to cancel (`revive-update rollback`)" % slot)


def parity_refusal(slot, problems, after_writes):
    """The refusal for a partition table that is not as the bootloader needs it for `slot`, when a switch is about to start
    from it. The table itself has not been written to yet. `after_writes`: the update that is switching has written to the
    other slot already (the firmware, the boot partition, revive/slots), so the refusal does not say that nothing was
    changed: what was written is for the message of the cleanup (Updater.abandon)."""
    changed = "The partition table was not changed" if after_writes else "Nothing was changed"
    return ("the partition table is not as the bootloader needs it for slot %s: %s. %s (`revive-update status` shows this "
            "check, docs/UPDATES.md says what it looks for)" % (slot, "; ".join(problems), changed))


def switch_verdict(after, new, failed):
    """'switched', 'unchanged' or 'broken': what the table read back after the sgdisk run for slot `new` says (`after`: its
    entries, None when it could not be read; `failed`: sgdisk did not report success, or was interrupted).
      switched   the table is as the bootloader needs it for `new`, whatever sgdisk said about it;
      unchanged  sgdisk failed and the table is as it was (as it is for the slot being left): nothing to repair;
      broken     anything else, sgdisk reporting success while the table did not change included."""
    if after is None:
        return "broken"
    if not parity_problems(after, new):
        return "switched"
    if failed and not parity_problems(after, other_slot(new)):
        return "unchanged"
    return "broken"


def written_summary(other, written, rewritten, restored, started=False):
    """What a failed update leaves written, for the end of its message: what went to the other slot (`written`: the firmware
    copies and the boot partition, which cannot be undone; that slot is not the active one) and what became of
    revive/slots: rewritten (and put back, or not), unreadable (`rewritten` None: written back as it was, or not), or,
    when the update had begun to rewrite it (`started`) and the file is as it was, not rewritten. '' when nothing was
    written."""
    parts = []
    if written:
        parts.append("%s (slot %s, which is not the active slot)" % (", ".join(written), other))
    if rewritten is None:
        parts.append("revive/slots could not be read back and %s" % ("was written again as it was before the update"
                                                                     if restored else "could NOT be written again"))
    elif rewritten:
        parts.append("revive/slots was rewritten and %s" % ("put back as it was" if restored else "could NOT be put back"))
    elif started and parts:
        parts.append("revive/slots was not rewritten")
    return "; ".join(parts)


def slots_rewritten(now, old):
    """Was revive/slots rewritten, going by the file as it is now (`now`: its bytes, None when there is no file) and as it
    was before the update (`old`, the same way)? Not when they are the same, the same bytes or no file both times: the write
    did not happen, or did not get as far as the rename, and there is nothing to put back."""
    return now != old


def is_subvolume(info):
    """A btrfs subvolume root, from the lstat of it: a directory (a link to one is not, lstat does not follow it) whose inode
    number is 256, as the root directory of every subvolume has. A plain directory is not one, and must never be handed
    to `btrfs subvolume delete`."""
    return stat.S_ISDIR(info.st_mode) and info.st_ino == BTRFS_SUBVOLUME_INO


def is_inside(path, base):
    """True when `path` lies below the directory `base` (real paths; compared with the separator, so that root-10 is not
    inside root-1)."""
    return path.startswith(base.rstrip(os.sep) + os.sep)


def boot_image_path(root, lstat=os.lstat, realpath=os.path.realpath):
    """The new system's boot image under `root` (the snapshot), checked and ready to be read: its path, or None when the
    system has none (a component of /boot/revive/boot.img does not exist). A system that points the image somewhere else
    is refused (UpdateError): no component below `root` may be a symbolic link (each is looked at with lstat, which does not
    follow one), the image must be a regular file (a FIFO would make the read hang) and its real path must lie inside the
    real path of `root`. A link in /boot would otherwise lead out of the snapshot, into the running system or beyond, and
    whatever is there would be written to the boot partition."""
    path = root
    parts = BOOT_IMAGE.split("/")
    for index, part in enumerate(parts):
        path = join(path, part)
        here = "/" + "/".join(parts[:index + 1])
        try:
            mode = lstat(path).st_mode
        except FileNotFoundError:
            return None
        except OSError as e:
            raise UpdateError("cannot look at %s of the new system: %s" % (here, e))
        if stat.S_ISLNK(mode):
            raise UpdateError("%s of the new system is a symbolic link: not using it (a link in the new system could lead "
                              "out of it, into the running system or beyond)" % here)
        if index == len(parts) - 1:
            if not stat.S_ISREG(mode):
                raise UpdateError("%s of the new system is not a regular file: not using it" % here)
        elif not stat.S_ISDIR(mode):
            raise UpdateError("%s of the new system is not a directory: not using /%s" % (here, BOOT_IMAGE))
    real = realpath(path)
    if not is_inside(real, realpath(root)):
        raise UpdateError("/%s of the new system leads outside it (to %s): not using it" % (BOOT_IMAGE, real))
    return path


def private_namespace_command(environ, executable, script, args):
    """(argv, env) that re-executes this program in a mount namespace of its own, or None when it is in one already
    (NAMESPACE_MARKER is set in `environ`). `unshare --mount --propagation private` gives it a copy of the mounts that is made
    private at once, so nothing it mounts is seen by any other process and everything goes away when it exits. There is
    no --fork: the process, and the signals sent to it, stay the same."""
    if environ.get(NAMESPACE_MARKER):
        return None
    env = dict(environ)
    env[NAMESPACE_MARKER] = "1"
    return ["unshare", "--mount", "--propagation", "private", executable, script] + list(args), env


# ---------------------------------------------------------------- commands (lists)

def mount_top_command(device, target):
    """The top level of the btrfs filesystem that `device` holds. No `ro`: the same filesystem is mounted read-write as
    `/`, and a second mount cannot differ in that."""
    return ["mount", "-t", "btrfs", "-o", "subvolid=5", device, target]


def make_private_command(target):
    return ["mount", "--make-private", target]


def unmount_command(target):
    return ["umount", target]


def snapshot_command(source, target):
    return ["btrfs", "subvolume", "snapshot", source, target]


def delete_command(path):
    return ["btrfs", "subvolume", "delete", path]


def bind_commands(root):
    """[(mount command, target)]: the host's /proc, /sys, /dev, /dev/pts and /run bound into the chroot at `root`."""
    targets = [join(root, path.lstrip("/")) for path in BINDS]
    return [(["mount", "--bind", path, target], target) for path, target in zip(BINDS, targets)]


def resolv_command(root):
    return ["chroot", root, "test", "-e", "/etc/resolv.conf"]


def _in_chroot(root):
    return ["chroot", root, "env", "PATH=" + SYSTEM_PATH, "DEBIAN_FRONTEND=noninteractive"]


def apt_commands(root):
    """apt-get update, then full-upgrade, in the chroot at `root`. DEBIAN_FRONTEND only quiets debconf: the two dpkg
    options answer its prompt about a configuration file the user changed (keep theirs), which nobody is there to
    answer."""
    return [_in_chroot(root) + ["apt-get", "update"],
            _in_chroot(root) + ["apt-get", "-y", "-o", "Dpkg::Options::=--force-confdef",
                                "-o", "Dpkg::Options::=--force-confold", "full-upgrade"]]


def apt_clean_command(root):
    return _in_chroot(root) + ["apt-get", "clean"]


def size_command(device):
    return ["blockdev", "--getsize64", device]


def flush_command(device):
    """Drop what the kernel has cached of a device, so that the next read comes from the flash and not from memory."""
    return ["blockdev", "--flushbufs", device]


def sha256_command(device):
    return ["sha256sum", device]


def copy_command(source, target):
    """dd of a boot image, or of a whole partition, onto the block device `target` (the node, never a link to it)."""
    return ["dd", "if=" + source, "of=" + target, "bs=1M", "conv=fsync"]


def qbootctl_status_command():
    return ["qbootctl"]


def qbootctl_mark_good_command():
    return ["qbootctl", "-m"]


def describe(argv):
    return " ".join(argv)


# ---------------------------------------------------------------- files

def fsync_dir(path):
    if not hasattr(os, "O_DIRECTORY"):  # not POSIX: there is no directory to sync (only the tests run there)
        return
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def write_atomic(path, data):
    """Replace the file at `path` with `data` (bytes): write a temporary file next to it, sync it, rename it over
    `path`, sync the directory. The initramfs reads the file at every boot and sees the old one or the new one, never
    half of one. Nothing is written through a symbolic link: not the directory, not the file, and the temporary file is
    made fresh (O_EXCL, which never follows a link) after whatever an earlier run left under that name is removed."""
    directory = os.path.dirname(path)
    for place in (directory, path):
        if os.path.islink(place):
            raise UpdateError("%s is a symbolic link: not writing through it" % place)
    tmp = os.path.join(directory, "." + os.path.basename(path) + ".tmp")
    with contextlib.suppress(FileNotFoundError):
        os.unlink(tmp)  # removes a link itself, never what it points to
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_BINARY", 0)
    try:
        with os.fdopen(os.open(tmp, flags, 0o644), "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    except BaseException:
        with contextlib.suppress(OSError):
            os.unlink(tmp)
        raise
    fsync_dir(directory)


def read_host_mountinfo():
    with open("/proc/self/mountinfo", encoding="utf-8", errors="replace") as f:
        return f.read()


def read_host_cmdline():
    with open(CMDLINE, encoding="utf-8", errors="replace") as f:
        return f.read()


def read_optional(path):
    """The bytes of the file at `path`; None when there is no such file (any other failure to read it is an OSError)."""
    try:
        with open(path, "rb") as f:
            return f.read()
    except FileNotFoundError:
        return None


def resolve_partition(label, directory=PARTLABEL_DIR):
    """The block device node that /dev/disk/by-partlabel/<label> leads to. dd and sgdisk are about to write there, so
    anything else is refused: a label that is not a plain name, a link that leads to something that is not a block
    device (a regular file, a directory, nothing)."""
    if not valid_name(label):
        raise UpdateError("not a partition label: %r" % label)
    link = os.path.join(directory, label)
    real = os.path.realpath(link)
    try:
        mode = os.lstat(real).st_mode
    except OSError as e:
        raise UpdateError("cannot find the partition %s (%s): %s" % (label, link, e))
    if not stat.S_ISBLK(mode):  # lstat, so a link would not pass as a device either
        raise UpdateError("%s leads to %s, which is not a block device: not writing there" % (link, real))
    return real


def find_disk(device, sysfs="/sys/class/block"):
    """('/dev/mmcblk0', 37) for '/dev/mmcblk0p37': the disk the partition is on and its partition number, from sysfs
    (the `partition` file of the partition, and the directory the partition sits in)."""
    node = os.path.join(sysfs, os.path.basename(device))
    try:
        with open(os.path.join(node, "partition"), encoding="ascii") as f:
            number = int(f.read().strip())
        disk = os.path.basename(os.path.dirname(os.path.realpath(node)))
    except (OSError, ValueError) as e:
        raise UpdateError("cannot tell which disk %s is a partition of: %s" % (device, e))
    if not os.path.isdir(os.path.join(sysfs, disk)) or os.path.exists(os.path.join(sysfs, disk, "partition")):
        raise UpdateError("%s sits in %s in sysfs, which is not a whole disk" % (device, disk))
    return "/dev/" + disk, number


class Disks:
    """The block devices of the running phone: by label, by sysfs, read-only. The tests replace this with a fake."""

    def resolve(self, label):
        return resolve_partition(label)

    def locate(self, device):
        return find_disk(device)

    def read_head(self, disk, length):
        with open(disk, "rb") as f:
            return f.read(length)

    def sector_size(self, disk):
        """The logical sector size of a disk, from sysfs; 512 (an eMMC's) when sysfs does not say."""
        try:
            path = "/sys/class/block/%s/queue/logical_block_size" % posixpath.basename(disk)
            with open(path, encoding="ascii") as f:
                return int(f.read().strip())
        except (OSError, ValueError):
            return 512


def say(text):
    print(text, flush=True)


def complain(text):
    print(text, file=sys.stderr, flush=True)


# ---------------------------------------------------------------- the runner

def run_command(argv, capture=False):
    """The real runner: argv is run with no shell and no stdin. The output goes to the console, or comes back in
    Done.stdout (with stderr) when `capture` is set. A program that cannot be started raises OSError."""
    done = subprocess.run(argv, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE if capture else None,
                          stderr=subprocess.STDOUT if capture else None, encoding="utf-8", errors="replace")
    return Done(done.returncode, done.stdout or "")


@contextlib.contextmanager
def signals_blocked():
    """SIGINT, SIGTERM and SIGHUP wait while the block runs and arrive when it is left (signal.pthread_sigmask). The partition
    table switch runs in it: a program started inside inherits the mask, so Ctrl-C and a dropped SSH session can neither cut
    sgdisk off in the middle of a write nor skip the read-back that says what it left. Where there is no signal mask (not
    POSIX: only the tests run there) nothing is held."""
    mask = getattr(signal, "pthread_sigmask", None)
    numbers = [getattr(signal, name) for name in HELD_SIGNALS if hasattr(signal, name)]
    if mask is None or not numbers:
        yield
        return
    before = mask(signal.SIG_BLOCK, numbers)
    try:
        yield
    finally:
        mask(signal.SIG_SETMASK, before)


# ---------------------------------------------------------------- commands

class Updater:
    """The commands of revive-update. Every command it runs goes through `runner(argv, capture) -> Done`. What else it
    touches can be replaced too (the host's mountinfo and kernel command line, the free space, the directory the top
    level is mounted on, the block devices, lstat, and the signal mask of the slot switch), so the tests run all of it
    against a fake."""

    def __init__(self, runner=None, out=None, err=None, read_mountinfo=None, read_cmdline=None, free_bytes=None,
                 make_temp=None, disks=None, lstat=None, block_signals=None):
        self.runner = runner or run_command
        self.out = out or say
        self.err = err or complain
        self.read_mountinfo = read_mountinfo or read_host_mountinfo
        self.read_cmdline = read_cmdline or read_host_cmdline
        self.free_bytes = free_bytes or (lambda path: shutil.disk_usage(path).free)
        self.make_temp = make_temp or (lambda: tempfile.mkdtemp(prefix="revive-update-", dir=RUN_DIR))
        self.disks = disks or Disks()
        self.lstat = lstat or os.lstat
        self.block_signals = block_signals or signals_blocked
        self.switch = None  # the SwitchOutcome of the last switch_slot: how far the partition table got (None: not started)
        self.written = []  # what `update` has written to the other slot so far, for the message of a failure

    def run(self, argv, capture=False, check=True):
        """Run a command. With `check`, a failure raises UpdateError; without it the result is returned, and a program
        that cannot be started counts as status 127."""
        try:
            done = self.runner(argv, capture)
        except OSError as e:
            if check:
                raise UpdateError("cannot run %s: %s" % (argv[0], e))
            return Done(127, "")
        if check and done.returncode != 0:
            raise UpdateError("%s failed (status %d)" % (describe(argv), done.returncode))
        return done

    # -- what is true now

    def running_slot(self):
        """The slot this boot is: androidboot.slot_suffix on the kernel command line, the word the initramfs used to
        pick the system."""
        try:
            text = self.read_cmdline()
        except OSError as e:
            raise UpdateError("cannot read %s: %s" % (CMDLINE, e))
        slot = parse_slot_suffix(text)
        if slot is None:
            raise UpdateError("the kernel command line has no androidboot.slot_suffix=_a or _b: the bootloader did not "
                              "start this system as a slot, so there is no slot to switch")
        return slot

    def running_system(self):
        try:
            return parse_running_system(self.read_mountinfo())
        except OSError as e:
            raise UpdateError("cannot read the mounts: %s" % e)

    def root_device(self):
        """The device that backs the running `/`, from the mounts. The top level is mounted from it: not from a label,
        not from a guessed path."""
        try:
            device = parse_root_device(self.read_mountinfo())
        except OSError as e:
            raise UpdateError("cannot read the mounts: %s" % e)
        if device is None:
            raise UpdateError("/ is not a btrfs filesystem on a device under /dev (see `findmnt /`): revive-update "
                              "needs the btrfs layout of docs/UPDATES.md")
        return device

    def slot_table(self):
        """(disk, entries): the primary partition table of the disk that holds boot_a, read-only and checked (signature,
        both CRC32s). The disk and boot_a's partition number come from sysfs, and the table must agree with them. That disk
        must be the one that holds the running `/` too (check_same_disk): a partition label names nothing by itself, and a
        USB disk with a GPT of its own can carry a boot_a. Any other disk is refused before a byte of it is read."""
        boot_a = self.disks.resolve("boot_a")
        disk, number = self.disks.locate(boot_a)
        root_device = self.root_device()
        check_same_disk(disk, self.disks.locate(root_device)[0], root_device)
        try:
            data = self.disks.read_head(disk, GPT_READ_BYTES)
        except OSError as e:
            raise UpdateError("cannot read the partition table of %s: %s" % (disk, e))
        entries = parse_gpt(data, self.disks.sector_size(disk))
        found = [entry for entry in entries if entry.name == "boot_a"]
        if len(found) != 1 or found[0].number != number:
            raise UpdateError("the partition table of %s does not have boot_a as partition %d, as sysfs says"
                              % (disk, number))
        return disk, entries

    def device_for(self, disk, entry):
        """The block device node of a partition of the table: found by its label, and checked to be that very partition
        (the same disk, the same number), so that dd can never land on another disk's partition of the same name."""
        device = self.disks.resolve(entry.name)
        if self.disks.locate(device) != (disk, entry.number):
            raise UpdateError("%s/%s is not partition %d of %s, which is what the partition table says it is"
                              % (PARTLABEL_DIR, entry.name, entry.number, disk))
        return device

    def require_parity(self, entries, running, after_writes=False):
        """Refuse unless the partition table is as the bootloader leaves it for the running slot: the check that the switch
        below would start from. The table itself has not been written to yet when this refuses; `after_writes` says that
        something else has (update has written the other slot's partitions and revive/slots by now), which parity_refusal
        puts in its words."""
        problems = parity_problems(entries, running)
        if problems:
            raise UpdateError(parity_refusal(running, problems, after_writes))

    def require_ready(self, entries, running):
        """Refuse (nothing has been changed yet) unless an update may start: the partition table is as the bootloader leaves
        it for the running slot (table_state). A table that is as it should be for the other slot, because a switch was made
        and the phone has not restarted since, is refused with the way out; so is one that is neither."""
        state = table_state(entries, running)
        if state.kind == "pending":
            raise UpdateError(pending_message(state.slot))
        if state.kind == "broken":
            raise UpdateError(broken_table_message(state, running))

    def sha256(self, device):
        found = parse_sha256(self.run(sha256_command(device), capture=True).stdout)
        if found is None:
            raise UpdateError("sha256sum printed no checksum for %s" % device)
        return found

    @contextlib.contextmanager
    def top_level(self):
        """The top level of the btrfs filesystem (subvolid=5) that holds the running `/`, mounted from that device on a
        private directory for the length of the `with` block. The mount is made private so that what is mounted inside
        it later does not spread into other mount namespaces."""
        path = self.make_temp()
        mounted = False
        try:
            self.run(mount_top_command(self.root_device(), path))
            mounted = True
            self.run(make_private_command(path))
            yield path
        finally:
            stuck = False
            if mounted:
                stuck = self.run(unmount_command(path), check=False).returncode != 0
                if stuck:
                    self.err("cannot unmount %s: it stays mounted" % path)
            if not stuck:
                with contextlib.suppress(OSError):
                    os.rmdir(path)

    def load_slots(self, top):
        """(both slots with their systems, the bytes of revive/slots or None when there is no such file)."""
        try:
            with open(join(top, SLOTS_FILE), "rb") as f:
                raw = f.read()
        except FileNotFoundError:
            return effective_slots({}), None
        return effective_slots(parse_slots(raw.decode("utf-8", "replace"))), raw

    def exists(self, path):
        """Is there anything at `path`, a link included (lstat does not follow it)?"""
        try:
            self.lstat(path)
        except FileNotFoundError:
            return False
        return True

    def names(self, top):
        """Every name in @revive/ on the top level, sorted, whatever it is: a name that is taken is never used for a new
        snapshot (`btrfs subvolume snapshot` onto an existing directory, or a link to one, would put the snapshot inside
        it). @revive itself must not be a symbolic link."""
        base = join(top, SYSTEMS_DIR)
        try:
            if stat.S_ISLNK(self.lstat(base).st_mode):
                raise UpdateError("%s on the top level is a symbolic link: not using it" % SYSTEMS_DIR)
            return sorted(os.listdir(base))
        except FileNotFoundError:
            return []

    def systems(self, top):
        """The systems on the top level, sorted: the real subvolumes among those names. A symbolic link is not one (lstat
        does not follow it), and neither is a plain directory: a subvolume's root directory has inode number 256. Only
        these are ever deleted, so a link planted in @revive/ cannot lead `btrfs subvolume delete` anywhere."""
        base = join(top, SYSTEMS_DIR)
        found = []
        for name in self.names(top):
            try:
                if is_subvolume(self.lstat(join(base, name))):
                    found.append(name)
            except FileNotFoundError:  # gone since it was listed
                continue
        return found

    # -- the commands

    def status(self):
        running = self.running_system()
        try:
            current = self.running_slot()
        except UpdateError:
            current = None
        try:
            text = self.run(qbootctl_status_command(), capture=True).stdout
        except UpdateError as e:
            text = "qbootctl: %s" % e
        with self.top_level() as top:
            slots, _ = self.load_slots(top)
            existing = self.systems(top)
        self.out("Current slot: %s" % (current or "unknown"))
        self.out("Running system: %s" % (running or "not a subvolume of %s/" % SYSTEMS_DIR))
        for slot in SLOTS:
            notes = (["this boot"] if slot == current else []) + (["missing"] if slots[slot] not in existing else [])
            self.out("Slot %s: %s%s" % (slot, slots[slot], " (%s)" % ", ".join(notes) if notes else ""))
        self.out("Systems on disk: %s" % (", ".join(existing) or "none"))
        self.out("Partition table: %s" % self.table_report(current))
        self.out("qbootctl:")
        for line in text.strip().splitlines():
            self.out("  " + line)

    def table_report(self, current):
        """One line: does the partition table have the shape the slot switch starts from (table_state)? A switch that no
        restart has followed is not a fault: the table is as it should be for the other slot."""
        if current is None:
            return "not checked (this boot has no slot)"
        try:
            disk, entries = self.slot_table()
        except (UpdateError, OSError) as e:
            return "cannot be read: %s" % e
        state = table_state(entries, current)
        if state.kind == "broken":
            return "NOT as the bootloader needs it for slot %s (%s); update and rollback refuse" % (
                state.slot, "; ".join(state.problems))
        if state.kind == "pending":
            return ("ok: slot %s is active, restart to boot it (`revive-update rollback` cancels the switch)" % state.slot)
        return "ok: slot %s is the active slot of %s" % (current, disk)

    def update(self, min_free=MIN_FREE_MIB * MIB):
        """Upgrade a snapshot of the running system and make the other slot boot it. Returns the new system's name.
        Checked before anything is touched: the slot of this boot, the partition table (as the bootloader leaves it for this
        slot; a switch that no restart has followed is refused too, with the way out), the sizes of the slot pairs, the
        running system, the free space. Everything up to and including the upgrade can be undone by deleting the
        snapshot, and that is what any failure there does. Then the new system's boot image is picked and checked, before
        anything is written. After that the other slot's firmware and boot partitions are written (that cannot be undone, but
        the slot is not active and the next update writes them again), then revive/slots, and the partition table switch
        comes last. A failure up to the switch undoes what can be undone and says what could not be. Once sgdisk has started
        nothing more is undone (fail_update), except when sgdisk failed and the table reads back as it was: that is undone
        like any failure before it."""
        current = self.running_slot()
        other = other_slot(current)
        running = self.running_system()
        disk, entries = self.slot_table()
        self.require_ready(entries, current)
        pairs = slot_pairs(entries)
        check_pair_sizes(pairs)
        by_name = {entry.name: entry for entry in entries}
        boot_from = self.device_for(disk, by_name["boot_" + current])
        boot_to = self.device_for(disk, by_name["boot_" + other])
        self.switch, self.written = None, []
        with self.top_level() as top:
            slots, old = self.load_slots(top)
            existing = self.systems(top)
            check_update(slots, current, running, existing, self.free_bytes(top), min_free)
            name = next_root_name(self.names(top), slots)  # every name that is taken, not only the subvolumes
            snapshot = join(top, SYSTEMS_DIR, name)
            slots_path = join(top, SLOTS_FILE)
            if self.exists(snapshot):  # btrfs would put the snapshot *inside* an existing directory (or a link to one)
                raise UpdateError("%s/%s is already there: not making a snapshot on top of it" % (SYSTEMS_DIR, name))
            self.out("Snapshot of %s as %s" % (running, name))
            self.run(snapshot_command(join(top, SYSTEMS_DIR, running), snapshot))
            write_started = False  # after a failure, revive/slots is looked at only once the update began writing it
            try:
                self.upgrade(snapshot)
                source = self.boot_source(snapshot, boot_from, boot_to)  # picked and checked before anything is written
                self.sync_firmware(disk, pairs, current)
                self.out("Writing %s to %s (boot_%s)" % (source, boot_to, other))
                self.written.append("boot partition boot_" + other)
                self.run(copy_command(source, boot_to))
                write_started = True
                write_atomic(slots_path, format_slots(dict(slots, **{other: name})).encode("utf-8"))
                self.out("Slot %s now boots %s" % (other, name))  # said once the new file is in place, not before
                self.switch_slot(other, after_writes=True)
            except BaseException as e:
                self.fail_update(e, other, snapshot, slots_path, old, write_started)
                raise
        self.out("Slot %s is active and boots %s. Restart the phone to finish the update." % (other, name))
        self.out("The old system stays in slot %s; `revive-update rollback` returns to it." % current)
        return name

    def upgrade(self, root):
        """apt-get update and full-upgrade in the snapshot at `root`: a chroot with the host's /proc, /sys, /dev,
        /dev/pts and /run bound (/run is what /etc/resolv.conf points into). Each bind is made private at once: the
        host's /dev, /run and /sys are shared mounts, and a bind of a shared mount would join their peer group, so
        mounting /dev/pts would stack a second devpts on the phone's own, and a mount the phone makes under /run
        meanwhile (a login's /run/user/<uid>) would appear inside the snapshot and keep its /run from being
        unmounted. The binds are always taken down again; one that will not go raises MountsBusy."""
        mounted = []
        try:
            for command, target in bind_commands(root):
                self.run(command)
                mounted.append(target)
                self.run(make_private_command(target))
            if self.run(resolv_command(root), check=False).returncode != 0:
                raise UpdateError("the new system has no usable /etc/resolv.conf (is systemd-resolved running?)")
            for command in apt_commands(root):
                self.out("apt-get %s in the new system" % command[-1])
                self.run(command)
            self.run(apt_clean_command(root), check=False)  # the downloaded packages are not worth their space
        finally:
            self.unbind(mounted)

    def unbind(self, targets):
        stuck = [target for target in reversed(targets)
                 if self.run(unmount_command(target), check=False).returncode != 0]
        if stuck:
            raise MountsBusy("cannot unmount %s" % ", ".join(stuck))

    def boot_source(self, root, current_device, target_device):
        """What is written to the boot partition of the other slot: the new system's own boot image when it has one, else a
        copy of this slot's boot partition. The image is found by boot_image_path (no symbolic link anywhere below the
        snapshot, a regular file inside it) and checked here (an Android boot image that fits the partition). update runs
        this before anything is written, so a bad image costs the snapshot and nothing else. build.sh cannot put
        /boot/revive/boot.img into the rootfs (the boot image is made after it), so until the kernel is a package (phase 3)
        the copy is what happens."""
        image = boot_image_path(root, self.lstat)
        if image is None:
            self.out("The new system has no /%s: copying this slot's boot partition" % BOOT_IMAGE)
            return current_device
        with open(image, "rb") as f:
            head = f.read(len(BOOT_MAGIC))
            size = os.fstat(f.fileno()).st_size
        partition = parse_size(self.run(size_command(target_device), capture=True).stdout)
        check_boot_image(head, size, partition)
        return image

    def sync_firmware(self, disk, pairs, running):
        """Copy the running slot's firmware partitions (every pair but boot and system) over the other slot's where the two
        differ, as an Android OTA writes every partition of the slot it installs to. vendor is one of them: revive mounts
        vendor_<slot>. Each copy is synced and checked by sha256, reading from the flash again, not from the cache. Each
        target is noted in `self.written` before it is written: a copy that fails half way has written all the same."""
        devices, digests = {}, {}
        for pair in pairs:
            if pair.base in SYNC_SKIP:
                continue
            for entry in (pair.a, pair.b):
                devices[entry.name] = self.device_for(disk, entry)
                digests[entry.name] = self.sha256(devices[entry.name])
        copies = firmware_copies(pairs, digests, running)
        if not copies:
            self.out("The firmware partitions of both slots are the same")
        for source, target in copies:
            self.out("Copying %s to %s (they differ)" % (source.name, target.name))
            self.written.append("firmware " + target.name)
            self.run(copy_command(devices[source.name], devices[target.name]))
            self.run(flush_command(devices[target.name]))
            if self.sha256(devices[target.name]) != digests[source.name]:
                raise UpdateError("%s does not match %s after copying it" % (target.name, source.name))

    def switch_slot(self, new, after_writes=False):
        """Make slot `new` the one the bootloader boots, the way ABL's own set_active does it (docs/UPDATES.md, "The slot
        switch"): refuse unless the partition table is as the bootloader leaves it for the slot it is leaving, run one sgdisk
        on the disk, read the table back and judge it. SIGINT, SIGTERM and SIGHUP are held from just before sgdisk until
        that judgment is made (sgdisk inherits the mask, so Ctrl-C cannot cut it off in the middle of a write either): an
        interrupt cannot make the read-back skipped, and it is raised only afterwards. `self.switch` says how far it got,
        for a caller that cleans up. The ways out: it worked (an interrupt that came meanwhile is raised after the note
        that it did); UpdateError, and the table is as it was (nothing was started, or sgdisk failed and the table reads back
        unchanged); SwitchBroken, the table was written, or may have been, and does not read back right (nothing is
        repaired here, and nothing may be undone). `after_writes`: the caller has written to the other slot already (update
        has: the firmware, the boot partition and revive/slots), so the refusal of the first check does not say that nothing
        was changed."""
        old = other_slot(new)
        disk, entries = self.slot_table()
        self.require_parity(entries, old, after_writes)
        command = sgdisk_command(disk, entries, new)
        self.out("Making slot %s the active slot (partition table of %s)" % (new, disk))
        self.switch = None
        owed = []  # interrupts that came while the signals were held: raised once the table has been judged, not before
        try:
            with self.block_signals():
                self.switch = SwitchOutcome("started", STARTED_MESSAGE, None)
                self.switch = self.write_table(disk, command, new, owed)
        except BaseException as e:  # a held signal, raised as the mask comes off (the table has been judged by then)
            owed.append(e)
        outcome = self.switch
        if outcome is None:  # the mask could not be set: sgdisk was never started, nothing has changed
            raise owed[0]
        if outcome.kind == "started":  # something unforeseen inside the mask: nobody knows what sgdisk did
            reason_why = "it was not read back (%s)" % (reason(owed[0]) if owed else "unknown error")
            outcome = self.switch = SwitchOutcome("broken", broken_switch_message(disk, new, reason_why), None)
        if outcome.kind == "broken":
            raise SwitchBroken(outcome.message)
        if outcome.kind == "unchanged":
            raise outcome.error  # sgdisk failed (or was interrupted) and the table is as it was: nothing to repair
        if outcome.message:
            self.err(outcome.message)
        if owed:
            self.err("Slot %s is the active slot: the partition table was switched and read back before the interrupt "
                     "was handled." % new)
            raise owed[0]

    def write_table(self, disk, command, new, owed):
        """The part of the switch that runs with the signals held: sgdisk, then the table read back and judged (by
        switch_verdict). Returns the SwitchOutcome. A failed sgdisk is not the end of it, and neither is an interrupt that got
        past the mask (it goes to `owed`): the table is read back all the same, because that is the only way to know what it
        holds."""
        failure = None
        try:
            self.run(command)
        except UpdateError as e:
            failure = e
        except BaseException as e:
            failure = e
            owed.append(e)
        self.run(flush_command(disk), check=False)  # the next read must come from the flash, not from memory
        why = None
        try:
            after = self.slot_table()[1]
        except (UpdateError, OSError) as e:
            after, why = None, "it cannot be read back: %s" % e
        kind = switch_verdict(after, new, failure is not None)
        failed = reason(failure) if failure is not None else None
        if kind == "switched":
            note = "" if failure is None else "%s, but the partition table reads back as switched" % failed
            return SwitchOutcome("switched", note, None)
        if kind == "unchanged":
            return SwitchOutcome("unchanged", "", failure)
        return SwitchOutcome("broken", broken_switch_message(disk, new, why or "; ".join(parity_problems(after, new)),
                                                             failed), None)

    def fail_update(self, error, other, snapshot, slots_path, old, write_started=False):
        """What a failed update does, by how far the partition table got (self.switch). Before sgdisk, or when sgdisk failed
        and the table reads back as it was: undo what can be undone (abandon). Once the table was written, or may have been,
        nothing is undone, however the update got here (an interrupt that arrives after the switch included): the snapshot
        and revive/slots are what the slot that boots next needs, and nobody can say that is not the other slot.
        `write_started`: the update had begun to rewrite revive/slots (only then does abandon look at the file)."""
        kind = self.switch.kind if self.switch is not None else None
        if kind in (None, "unchanged"):
            self.abandon(other, snapshot, slots_path, old, keep=isinstance(error, MountsBusy),
                         write_started=write_started)
        elif kind == "switched":
            self.err("The partition table was switched: slot %s is active and boots %s. Restart the phone to finish the "
                     "update." % (other, posixpath.basename(snapshot)))
        elif not isinstance(error, SwitchBroken):
            self.err(self.switch.message)

    def abandon(self, other, snapshot, slots_path, old, keep, write_started=False):
        """An update failed before the partition table was switched: put revive/slots back if it was rewritten (that is
        decided from the file, see put_slots_back), then delete the snapshot, unless a mount is still inside it, and say what
        stays written all the same: the firmware copies and the boot partition of the other slot cannot be undone (that slot
        is not the active one, and the next update writes them again). `write_started`: the update had begun to rewrite
        revive/slots; only then is the file looked at. Never raises: the error that got us here is the
        one to report."""
        rewritten, restored = self.put_slots_back(slots_path, old, write_started)
        left = written_summary(other, self.written, rewritten, restored, write_started)
        name = posixpath.basename(snapshot)
        deleted = False
        if keep:
            self.err("Leaving the snapshot %s in place: a mount is still inside it. Restart the phone and delete it "
                     "with btrfs subvolume delete." % snapshot)
        elif self.run(delete_command(snapshot), check=False).returncode != 0:
            self.err("Could not delete the snapshot %s: delete it with btrfs subvolume delete." % snapshot)
        else:
            deleted = True
        if deleted and not left:
            self.err("Deleted the snapshot %s; nothing else was changed." % name)
        elif deleted:
            self.err("Deleted the snapshot %s. Written, and not undone: %s." % (name, left))
        elif left:
            self.err("Written, and not undone: %s." % left)

    def put_slots_back(self, slots_path, old, write_started):
        """(rewritten, restored): was revive/slots rewritten by the update that failed, and is it the old file again.
        A file the update had not begun to write (`write_started` false) is not looked at: nothing is put back and nothing
        is claimed, whoever else may have changed it. Otherwise it is decided from the file as it is on disk
        (slots_rewritten), not from what the update meant to do: the write may have failed before the rename (the old file
        is still there) or after it. A file that is as it was, the same bytes or absent when it was absent, was not
        rewritten, and nothing is written to it. A file that cannot be read cannot be judged: the old file is written back
        all the same (harmless), and rewritten is None, "cannot tell", so that no message claims either way. Never
        raises."""
        if not write_started:
            return False, False
        try:
            rewritten = slots_rewritten(read_optional(slots_path), old)
        except OSError as e:
            self.err("cannot read revive/slots to see whether it was rewritten: %s" % e)
            return None, self.restore_slots(slots_path, old)
        if not rewritten:
            return False, False
        return True, self.restore_slots(slots_path, old)

    def restore_slots(self, slots_path, old):
        """Put revive/slots back as `old` (None: no file at all). True when that worked; never raises."""
        try:
            if old is None:
                with contextlib.suppress(FileNotFoundError):
                    os.unlink(slots_path)
            else:
                write_atomic(slots_path, old)
        except (OSError, UpdateError) as e:
            self.err("cannot put revive/slots back: %s" % e)
            return False
        return True

    def rollback(self):
        """Make the other slot active, by the same partition table switch as an update: the next restart boots its system.
        When a switch is pending (the table is already as it should be for the other slot: an update or a rollback that no
        restart has followed) there is nothing to go back to, and rollback cancels it: the running slot becomes the active
        one again. A table that is neither is refused."""
        current = self.running_slot()
        other = other_slot(current)
        running = self.running_system()
        state = table_state(self.slot_table()[1], current)
        if state.kind == "broken":
            raise UpdateError(broken_table_message(state, current))
        if state.kind == "pending":
            self.switch_slot(current)
            self.out("Cancelled: slot %s (%s) is the active slot again, the next restart boots it. It counts as not yet "
                     "successful until revive-boot-ok marks it, a minute after that boot."
                     % (current, running or "this system"))
            return
        with self.top_level() as top:
            slots, _ = self.load_slots(top)
            existing = self.systems(top)
        check_rollback(slots, current, running, existing)
        self.switch_slot(other)
        self.out("Slot %s is active and boots %s. Restart the phone to go back to it." % (other, slots[other]))

    def mark_good(self):
        """Tell the bootloader that this boot worked, then delete the systems no slot boots any more. The mark comes
        first and nothing before it can fail: whatever is wrong with the cleanup, the slot must be marked."""
        self.run(qbootctl_mark_good_command())
        self.out("This boot is marked successful.")
        try:
            self.prune()
        except (UpdateError, OSError) as e:
            raise UpdateError("this boot is marked successful, but deleting the old systems failed: %s" % e)

    def prune(self):
        running = self.running_system()
        if running is None:
            raise UpdateError("cannot tell which system is running, so no old system is deleted")
        with self.top_level() as top:
            slots, _ = self.load_slots(top)
            for name in prune_candidates(self.systems(top), slots, running):
                self.out("Deleting the old system %s" % name)
                self.run(delete_command(join(top, SYSTEMS_DIR, name)))


# ---------------------------------------------------------------- command line

@contextlib.contextmanager
def terminate_cleanly():
    """SIGTERM and SIGHUP (the SSH session of a running update drops) end the program the way Ctrl-C does, through the
    cleanup in Updater.update, instead of killing it with the snapshot and the binds in place. A signal that is ignored when
    the program starts stays ignored: `nohup revive-update update` leaves SIGHUP ignored on purpose, and a handler would end
    the update at the very hangup that nohup is there to survive."""
    def stop(signum, frame):
        raise SystemExit(128 + signum)

    old = {}
    for name in ("SIGTERM", "SIGHUP"):
        number = getattr(signal, name, None)
        if number is not None and signal.getsignal(number) is not signal.SIG_IGN:
            old[number] = signal.signal(number, stop)
    try:
        yield
    finally:
        for number, handler in old.items():
            signal.signal(number, handler)


def enter_private_namespace(args, environ=None, execvpe=None):
    """Run the rest of the program in a mount namespace of its own: re-executes it under `unshare --mount --propagation
    private` (never returns), or returns at once when it is in one already. Every mount the program makes (the top level of the
    filesystem, the binds into the snapshot) then stays invisible to every other process, and goes away when it exits: a
    `mount --make-private` after the mount would come too late, the mount event has already propagated by then. When unshare
    cannot be started the program stops: carrying on in the phone's own namespace is exactly what this is there to prevent.
    `environ` and `execvpe` are for the tests."""
    found = private_namespace_command(os.environ if environ is None else environ, sys.executable or "python3",
                                      os.path.abspath(sys.argv[0]), args)
    if found is None:
        return
    argv, env = found
    sys.stdout.flush()
    sys.stderr.flush()
    try:
        (execvpe or os.execvpe)(argv[0], argv, env)
    except OSError as e:
        raise UpdateError("cannot start a private mount namespace (%s): %s" % (argv[0], e))


def build_parser():
    ap = argparse.ArgumentParser(prog="revive-update", description="Update the phone from itself, and go back when an "
                                 "update goes wrong (docs/UPDATES.md). Run as root.")
    sub = ap.add_subparsers(dest="command", required=True)
    sub.add_parser("status", help="the current slot, the system each slot boots, the partition table check, and "
                                  "qbootctl's flags")
    s = sub.add_parser("update", help="upgrade a snapshot of the running system, then make the other slot boot it")
    s.add_argument("--min-free-mib", type=int, default=MIN_FREE_MIB, metavar="MIB",
                   help="refuse to start with less free space (default %(default)s)")
    sub.add_parser("rollback", help="make the other slot active: the next restart boots it")
    sub.add_parser("mark-good", help="mark this boot successful, then delete the systems no slot boots any more")
    return ap


def main(argv=None, updater=None, geteuid=None, namespace=None):
    """`namespace(args)` moves the program into its private mount namespace; it runs once the command line is known and root
    is confirmed (so `--help` and a usage error never need `unshare`). A real run gets enter_private_namespace; an `updater`
    that is passed in is a test's, with no mounts to hide, and gets none unless the test brings its own."""
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "update" and args.min_free_mib < 0:
        parser.error("--min-free-mib must not be negative")
    euid = geteuid or getattr(os, "geteuid", None)
    if euid is not None and euid() != 0:
        complain("revive-update: run it as root: sudo revive-update %s" % args.command)
        return 1
    if namespace is None and updater is None:
        namespace = enter_private_namespace
    guard = contextlib.nullcontext() if updater else terminate_cleanly()
    updater = updater or Updater()
    try:
        if namespace is not None:
            namespace(list(sys.argv[1:] if argv is None else argv))
        with guard:
            if args.command == "status":
                updater.status()
            elif args.command == "update":
                updater.update(args.min_free_mib * MIB)
            elif args.command == "rollback":
                updater.rollback()
            else:
                updater.mark_good()
    except (UpdateError, OSError) as e:
        complain("revive-update: %s" % e)
        return 1
    except KeyboardInterrupt:
        complain("revive-update: interrupted")
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
