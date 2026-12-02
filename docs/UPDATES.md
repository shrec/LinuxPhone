# Updates without a PC

How revive updates itself on the phone, and how it gets back to a working system when an update goes wrong.
This is the design; the phases below say what is built and what is next.

## Goals

- The phone updates itself: no PC, no cable, no account, no revive server.
- A failed update never leaves a phone that does not boot: it falls back to the system it had before, by itself.
- revive stays ordinary Debian: `apt install` keeps working and what the user installed survives an update.
- The user's files are never rolled back.

## Layout

The Mi A2 is an Android A/B device: two boot partitions (`boot_a`, `boot_b`) and a bootloader that keeps, per
slot, an "active", a "successful" flag and a retry count (`qbootctl` reads and sets them). revive uses the two
boot slots as they are and keeps two root filesystems as btrfs subvolumes on `userdata`:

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

`revive-update` (root) does, on the running phone:

1. `btrfs subvolume snapshot` of the running root into a new `root-<n+1>`. Instant, and it shares all unchanged
   blocks, so an update costs only the space of what changes.
2. In the snapshot (chroot with `/proc`, `/sys`, `/dev`, `/run` bound): `apt-get update` and
   `apt-get full-upgrade`. The running system is never touched, so a half-done upgrade cannot break it.
3. Writes the snapshot's boot image (`/boot/revive/boot.img`, which the kernel package updates) to the other
   slot's boot partition, and the other slot's line in `revive/slots`.
4. `qbootctl -s <other slot>`: the other slot becomes active with a fresh retry count and "successful" unset.
5. Asks for a restart.

After the restart, `revive-boot-ok.service` marks the slot successful (`qbootctl -m`) once the shell is up, and
deletes system snapshots older than the previous one.

## Rollback

- Automatic: if the new system never gets as far as `revive-boot-ok`, the slot is never marked successful; the
  bootloader counts the failed boots down and then boots the other slot, which is the old system, unchanged.
- By hand: `revive-update --rollback` makes the other slot active again (for a system that boots but is broken).

## Where updates come from

- Debian packages: the Debian mirrors, as on any Debian system (signed by Debian).
- revive's own parts (the shell, the market, the camera app, the kernel and the device files): today they are
  built into the image. Phase 3 packages them as `.deb`s in a signed apt repository built by CI, so they
  update through the same `apt-get full-upgrade`.

## Phases

1. Layout (built): `build.sh` writes the btrfs `userdata` image with `@revive/root-1`, `@home` and `revive/slots`; the
   initramfs mounts the slot's subvolume; `/etc/fstab` mounts `@home`. Changing to it wipes `userdata` once.
2. `revive-update` and `revive-boot-ok.service`, with a test of the slot logic, and a measured rollback on the
   Mi A2 (a slot whose boot never reaches `revive-boot-ok` must fall back).
3. revive's components as `.deb` packages in a signed apt repository (CI builds them, GitHub Pages hosts them).
4. Settings > System > Updates: check, update, restart, roll back.
