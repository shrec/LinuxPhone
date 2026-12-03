# Updates without a PC

How revive updates itself on the phone, and how it gets back to a working system when an update goes wrong.
This is the design; the phases below say what is built and what is next.

## Goals

- The phone updates itself: no PC, no cable, no account, no revive server.
- A failed update never leaves a phone that does not boot: it falls back to the system it had before, by itself.
- revive stays ordinary Debian: `apt install` keeps working and what the user installed survives an update.
- The user's files are never rolled back.

## Layout

The Mi A2 is an Android A/B device: two boot partitions (`boot_a`, `boot_b`) and a bootloader (Qualcomm's ABL) that keeps,
per slot, an "active" flag, a priority, a "successful" flag and a retry count in the attribute bits of the slot's
partitions in the GPT, and the active slot a second time in their type GUIDs (see "The slot switch"; `qbootctl -m` marks
a boot successful). revive uses the two boot slots as they are and keeps two root filesystems as btrfs subvolumes on
`userdata`:

```
userdata (btrfs, label lp_root)
├── @revive/root-<n>   the system; one per slot, made from each other by snapshot
├── @home              /home, never snapshotted with the system, never rolled back
└── revive/slots       which subvolume each slot boots: "a=root-3" and "b=root-4"
```

The initramfs reads `androidboot.slot_suffix` from the kernel command line, looks the slot up in `revive/slots`
and mounts that subvolume as `/`. `@home` is mounted at `/home` by `/etc/fstab`. Both boot slots carry the
same kind of boot image; the bootloader picks the slot.

## An update

`revive-update update` (root) does, on the running phone:

1. Checks first, and stops with nothing changed: the running system must be the one this slot boots (`revive/slots`; two
   slots that boot the same system, as after a flash, are fine), the partition table must be as the bootloader leaves it
   for the running slot and the two partitions of every pair that gets written must have the same size (see "The slot
   switch"), and at least 512 MiB must be free (`--min-free-mib` changes that). A table that is as it should be for the
   *other* slot is a switch that no restart has followed (an `update` or a `rollback` was made and the phone has not
   restarted since): `update` refuses with "restart first, or rollback to cancel". The running slot is the
   `androidboot.slot_suffix` of the kernel command line; the top level of the filesystem is mounted from the device that
   backs `/` (found in `/proc/self/mountinfo`, not guessed from a label) on a temporary directory.
   All of this runs in a **mount namespace of its own**: before it mounts anything, the program re-executes itself under
   `unshare --mount --propagation private` (the environment variable `REVIVE_UPDATE_PRIVATE_MOUNTS` marks the second run).
   Nothing it mounts, the top level and the binds into the snapshot, is then seen by any other process, and all of it goes
   away when the program ends. A `mount --make-private` after the mount would come too late: the mount has already reached
   the shared mounts of the phone by then. If `unshare` cannot be started the program stops; it never carries on in the
   phone's own mount namespace.
2. `btrfs subvolume snapshot` of the running root into a new `root-<n+1>` (n is the highest number among every name in
   `@revive/` and in `revive/slots`, so a name is never used twice, and never one that anything already holds: btrfs would
   put a snapshot *inside* an existing directory). Instant, and it shares all unchanged blocks, so an update costs only
   the space of what changes. Only real subvolumes count as systems: an entry of `@revive/` is one when it is a directory
   (never a symbolic link; `lstat` does not follow one) whose inode number is 256, as the root of every btrfs subvolume's
   is. `@revive` itself must not be a symbolic link. `mark-good` deletes only systems in that sense.
3. In the snapshot (chroot with `/proc`, `/sys`, `/dev`, `/dev/pts` and `/run` bound; `/etc/resolv.conf` points into
   `/run`, which is how apt gets DNS): `apt-get update` and `apt-get full-upgrade`, with no prompts (a configuration file
   the user changed stays as it is). Each bind is also made private at once (the namespace already keeps the program's
   mounts to itself; this is the explicit second line), so nothing the phone mounts meanwhile reaches into the snapshot
   and nothing mounted there reaches the phone. The running system is never touched, so a half-done upgrade cannot break
   it. If this fails, the binds are taken down and the snapshot is deleted; nothing else has changed.
4. Picks the boot image and checks it, **before anything is written**: the snapshot's `/boot/revive/boot.img` when it has
   one, otherwise a copy of this slot's boot partition. The image is used only if no component of `boot/revive/boot.img`
   below the snapshot is a symbolic link (each one is looked at with `lstat`), it is a regular file whose real path lies
   inside the snapshot, and it is an Android boot image that fits the partition. A bad image costs the snapshot and
   nothing else. `build.sh` cannot put `/boot/revive/boot.img` into the rootfs (the boot image is made after it), so until
   phase 3 packages the kernel the copy is what happens, and an update does not change the kernel.
5. Copies the running slot's firmware partitions that differ onto the other slot's (every pair except `boot` and
   `system`, checked by sha256; `vendor` is one of them, because revive mounts `vendor_<slot>` for the speaker amplifier's
   firmware), then writes the boot image to the other slot's boot partition.
6. Writes the other slot's line in `revive/slots`: a temporary file, synced, renamed over the old one, so the initramfs
   never reads half a file. Nothing is written through a symbolic link: not the file, not its directory, not the temporary
   file; and a partition is written through the block device node that its `by-partlabel` link leads to, which must be a
   block device.
7. Makes the other slot the active one: the slot switch below, one `sgdisk` on the partition table, then a check that the
   table reads back right.
8. Says that a restart finishes the update. It does not restart by itself. A restart can hang after the modem stops
   (NF-2026-00012, a kernel bug); the update itself is already safe at that point: the table is switched and has been read
   back, and the slot that boots next is the new one.

A failure after step 3 deletes the snapshot too and puts `revive/slots` back. What was written to the other slot stays,
because a partition write cannot be undone (that slot is not the active one, so nothing boots from it, and the next update
writes it again): the message names it, the firmware copies, the boot partition and `revive/slots`, and says "nothing else
was changed" only when nothing had been written. If a mount inside the snapshot will not go away, the snapshot is kept:
deleting it would reach through the bind into the running system. From just before `sgdisk` in step 7 nothing is undone
any more unless the table reads back as it was: `SIGINT`, `SIGTERM` and `SIGHUP` are held until the partition table has been
read back and judged, so an interrupt cannot make the read-back skipped, and it is raised only afterwards. If the table
reads back as it was (`sgdisk` failed), the update is undone as above. If it reads back as switched, the update stands
whatever comes after, and the message says which slot is active. If it does not read back right, nothing more is changed,
not even the snapshot (nobody knows which slot boots now). Before the switch `SIGTERM`, `SIGHUP` (an SSH session that drops)
and Ctrl-C go through the same cleanup, except a signal that was ignored when the program started (`nohup` leaves `SIGHUP`
ignored, and it stays ignored); on a flaky link run the update in `tmux`, with `nohup` or with `systemd-run`.

After the restart, `revive-boot-ok.timer` starts `revive-boot-ok.service` 60 seconds after boot (a timer, not a service
that waits: a service that sleeps would hold up `multi-user.target`). The service fails at once, and marks nothing, when
`revive-shell.service` is not running (`Requisite=`: it does not start the shell, which would make the check pass), and
otherwise runs `revive-update mark-good`: `qbootctl -m` marks the slot successful, and then the `root-<n>` subvolumes that
neither slot names are deleted, except the running one and any numbered above the newest that a slot names (that is an
update still being made). If the deleting fails, the slot is marked all the same and the command says so.

`revive-update status` prints the current slot, the system each slot boots, whether the partition table passes the check of
the next section (ok; "slot X is active, restart to boot it" for a switch that no restart has followed; or not as the
bootloader needs it, and then `update` and `rollback` refuse), and qbootctl's own flags. Like every command it needs root
(`sudo revive-update status`). `build.sh` makes the filesystem 3 GiB big, so look at `df /` first; when the userdata
partition is bigger, `btrfs filesystem resize max /` grows the filesystem to it (`update` says so when it refuses for lack
of space).

## The slot switch

`qbootctl -s` cannot make a slot active on the Mi A2 (qbootctl switches slots on UFS phones only; it fails on this eMMC
one), and flipping only the attribute bits of `boot_a` and `boot_b` by hand bricked the boot (measured, 2026-12-03). The
reason is that Qualcomm's bootloader (ABL) keeps the active slot a second time, in the partition **type GUIDs**. The
factory partition table gives the active slot's partitions their real type GUIDs and every partition of the inactive slot
the GUID `77036CD4-03D5-42BB-8ED1-37E5A88BAA34`, and ABL refuses to boot ("Device Error") unless `boot_<active>` has
`20117F86-E985-4357-B9EE-374BC1D8487D` and `system_<active>` has `97D7B011-54DA-4835-B3C4-917AD6E73D74`. ABL's own
`set_active` swaps the `_a` and `_b` type GUIDs of every pair, sets the boot attributes and marks the slot active (bit 50)
on all its partitions, in one write of the table. `revive-update` does the same, for `update` and for `rollback`:

1. It reads the primary GPT of the disk that holds `boot_a` (the disk and the partition number come from
   `/sys/class/block/<partition>`), read-only, and checks the signature and both CRC32s. That disk must be the disk that
   holds the running `/` (the device `/` is mounted from in `/proc/self/mountinfo`, placed the same way): a partition
   label names nothing by itself, and a USB disk with a GPT of its own can carry a `boot_a`. Any other disk is refused by
   `update` and `rollback` before a byte of it is read (`status` shows that the table cannot be read). A pair is a
   partition named `<x>_a` that has a partner `<x>_b` (19 on the Mi A2).
2. Before anything is written it checks the table for the slot that the boot attributes call active (the active bit,
   bit 50, and with two of them the higher priority, bits 48-49): `boot_<slot>` and `system_<slot>` must have the real
   GUIDs above and `boot_<other>` the inactive one. There are three cases:
   - the attributes name the running slot (`androidboot.slot_suffix`) and the table is right for it: `update` and
     `rollback` go on;
   - they name the *other* slot and the table is right for that one: a switch is **pending**, made by an `update` or a
     `rollback` that no restart has followed. `status` says "slot X is active, restart to boot it", `update` refuses
     ("restart first, or rollback to cancel") and `rollback` cancels it, by the same switch back to the running slot;
   - anything else: `update` and `rollback` refuse and change nothing; `revive-update status` shows the result.
3. Firmware (`update` only): an Android OTA writes every partition of the slot it installs to, so `update` copies the
   running slot's partitions onto the other slot's. Every pair except `boot` and `system` whose two partitions differ
   (measured on the Mi A2: `keymaster` and `mdtpsecapp` do; `vendor_a` and `vendor_b` were the same) is copied from the
   running slot to the other, synced, and checked by sha256. `boot` is written with the new boot image and `system` is
   Android's and unused; `vendor` is copied because revive mounts `vendor_<slot>` (the speaker amplifier's firmware,
   `tas2557_uCDSP.bin`). It refuses, before changing anything, when the two partitions of a pair that it would write
   differ in size. Nothing has the other slot's partitions in use: the Mi A2's `qcom-firmware` unit mounts only the
   running slot's `modem`, `bluetooth`, `vendor` and `persist` (read-only, by the slot suffix of the kernel command line).
4. One `sgdisk` on the disk: `-t N:GUID` swaps the type GUIDs of every pair; `boot_<new>` gets bits 48-53 set and 54-55
   clear (priority 3, active, retry count 7, not successful, bootable) and `boot_<old>` gets bits 50 and 48 clear and 49
   set (priority 2, not active); every other partition whose name ends in `_<new>` gets the active bit (50) set, and every
   one whose name ends in `_<old>` gets it cleared (`-A N:set:B` and `-A N:clear:B`). From just before it until the table
   has been read back (step 5) `SIGINT`, `SIGTERM` and `SIGHUP` are held, and `sgdisk` inherits that: Ctrl-C and a dropped
   SSH session can neither cut it off in the middle of a write nor make the read-back skipped.
5. It reads the table back and judges it. As the bootloader needs it for the new slot: done (if `sgdisk` reported an error
   all the same, it says so). `sgdisk` failed and the table is as it was: nothing was changed, and `update` undoes what it
   can (see above). Anything else, `sgdisk` reporting success while the table did not change included: it says so, names
   the recovery, `fastboot flash partition gpt_both0.bin` from the official ROM, and does not try to repair anything itself.

**Never change only the attribute bits** (with `sgdisk -A`, `qbootctl` or by hand): a table whose attribute bits and type
GUIDs name different slots is one that ABL does not boot.

## Rollback

- Automatic: if the new system never gets as far as `revive-boot-ok`, the slot is never marked successful; the
  bootloader counts the failed boots down and then boots the other slot, which is the old system, unchanged. A shell
  that crashes at start counts as a failed boot: `revive-boot-ok.service` fails when `revive-shell.service` is not running
  at the moment its timer fires (60 seconds after boot) and marks the slot only if it is. Measured on the Mi A2 (with
  `qbootctl.service` off, see below): a slot that never marked itself was booted six more times, its retry count going
  from 6 to 0, and then the bootloader went back to the other slot by itself.
- By hand: `revive-update rollback` makes the other slot active again (for a system that boots but is broken) with the same
  slot switch as an update, without the copying; the next restart boots it. It refuses when the other slot has no system,
  or boots the same one as this slot, or when the partition table is not as the bootloader leaves it for this slot. When a
  switch is pending (see "The slot switch", 2) there is nothing to go back to, and it cancels that switch instead: the
  running slot becomes the active one again. The slot that is switched to counts as not yet successful (the switch sets its
  attribute bits the way ABL's own `set_active` does) until `revive-boot-ok` marks it after the boot.

**`qbootctl.service` must stay off.** `qbootctl` itself comes from the Debian package that a device's `PACKAGES` names, and
that package ships `qbootctl.service` (`WantedBy=multi-user.target`, `ExecStart=/usr/bin/qbootctl -m`): it marks EVERY boot
successful. Measured on the Mi A2: after a boot in which nothing of revive ran, slot b had its successful bit set, so a
new system that does not work would never have fallen back. The Mi A2's `SERVICES` enable that unit, so `build.sh` masks it
(`systemctl mask qbootctl.service`, after the enable): marking a slot good is the job of `revive-boot-ok` alone.

## Where updates come from

- Debian packages: the Debian mirrors, as on any Debian system (signed by Debian).
- revive's own parts (the shell, the market, the camera app, the kernel and the device files): today they are
  built into the image. Phase 3 packages them as `.deb`s in a signed apt repository built by CI, so they
  update through the same `apt-get full-upgrade`.

## Phases

1. Layout (built): `build.sh` writes the btrfs `userdata` image with `@revive/root-1`, `@home` and `revive/slots`; the
   initramfs mounts the slot's subvolume; `/etc/fstab` mounts `@home`. Changing to it wipes `userdata` once.
2. `revive-update`, `revive-boot-ok.timer` and `revive-boot-ok.service` (built, and measured on the Mi A2): `build.sh`
   installs the tool (and `gdisk`, the package of `sgdisk`), enables the timer and masks `qbootctl.service`; the commands
   above and the slot switch are tested, the failure paths included, against a fake runner and a synthetic partition table
   (`tools/update/test_revive_update.py`, run in CI). Measured on the phone with the first version: `update`
   made `root-2`, upgraded 22 packages in it and copied `keymaster` and `mdtpsecapp` from slot a to slot b; it switched the
   table with one `sgdisk` command and read it back; the restart booted slot b on `root-2` (`findmnt /`); `mark-good`,
   then `rollback` and a restart gave slot a on `root-1`; and the automatic fallback works once `qbootctl.service` is off
   (six boots counted slot b's retries from 6 to 0, then the bootloader went back to slot a by itself). Still to measure:
   what changed since, which is the private mount namespace, the timer, the vendor sync and the checks of symbolic links
   and of a pending switch.
3. revive's components as `.deb` packages in a signed apt repository (CI builds them, GitHub Pages hosts them).
4. Settings > System > Updates: check, update, restart, roll back.
