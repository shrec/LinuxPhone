#!/bin/bash
# Publish a built image as a GitHub release:  tools/release.sh DEVICE [TAG] [--dry-run]
#
# Packages out/DEVICE/{boot.img,rootfs.img,vbmeta.img} (./build.sh DEVICE makes them) into out/DEVICE/release/:
#   boot.img, vbmeta.img   copied as they are
#   rootfs.img.xz          rootfs.img compressed with xz on all cores (rootfs.img stays, flash.sh needs it)
#   SHA256SUMS             checksums of the three files above, bare names so that `sha256sum -c` works after a download
#   release-notes.md       the release text, passed with --notes-file and not uploaded as a file
# then runs, from that folder:
#   gh release create TAG boot.img rootfs.img.xz vbmeta.img SHA256SUMS --target COMMIT --notes-file release-notes.md
#
#   TAG        default DEVICE-YYYY.MM.DD (UTC). A tag that does not exist yet is created at COMMIT, the HEAD of this
#              checkout (gh ignores --target for a tag that already exists).
#   --dry-run  package everything, print the files and the gh command, but do not call gh
#   -h, --help print the usage and exit
#
# The tag must match the image, so a real run needs a clean checkout whose HEAD is pushed: it refuses to publish when
# the working tree has uncommitted changes or HEAD is on no remote branch (--dry-run only warns). build.sh does not
# record the commit it built from, so run this right after the build, in the same checkout.
#
# DEVICE: only xiaomi-jasmine for now. The release notes are written for the Mi A2 (its bootloader steps, fastboot
# --slot=all) and must be extended per device before another DEVICE is accepted (see the ponytail comment below).
#
# Needs xz and sha256sum, and without --dry-run the GitHub CLI (gh), logged in. Runs in Git Bash and on Linux.
# The notes name APPS and LOCALES when out/DEVICE/build-options.txt has APPS= and LOCALES= lines (build.sh does not
# write that file yet); without it they are left out.
set -euo pipefail

print_usage() {
  cat <<'EOF'
usage: tools/release.sh DEVICE [TAG] [--dry-run]
  DEVICE     the device whose out/DEVICE images to publish (only xiaomi-jasmine for now)
  TAG        release tag, default DEVICE-YYYY.MM.DD (UTC)
  --dry-run  package the files and print what would be uploaded, but do not call gh
  -h, --help print this text
EOF
}
usage() { print_usage >&2; exit 1; }

DEVICE=""
TAG=""
DRY_RUN=0
for arg in "$@"; do
  case "$arg" in
    --dry-run) DRY_RUN=1 ;;
    -h|--help) print_usage; exit 0 ;;
    -*) echo "unknown option: $arg" >&2; usage ;;
    *) if [ -z "$DEVICE" ]; then DEVICE=$arg; elif [ -z "$TAG" ]; then TAG=$arg; else usage; fi ;;
  esac
done
[ -n "$DEVICE" ] || usage
# ponytail: the release notes below carry the Mi A2's flash steps only. For another device, keep its steps in
# devices/DEVICE/release-notes.md, have the notes come from that file, and drop this check.
[ "$DEVICE" = xiaomi-jasmine ] \
  || { echo "unsupported device: $DEVICE (only xiaomi-jasmine for now: the release notes carry the Mi A2's flash steps)" >&2; exit 1; }

SRC=$(cd "$(dirname "$0")/.." && pwd)
OUT=$SRC/out/$DEVICE
DIST=$OUT/release
DATE=$(date -u +%Y-%m-%d)   # read once: the default tag and the notes' Date line must agree, also around midnight
[ -n "$TAG" ] || TAG=$DEVICE-${DATE//-/.}

# Check everything before any work starts, also for --dry-run.
for f in boot.img rootfs.img vbmeta.img; do
  [ -s "$OUT/$f" ] || { echo "missing or empty out/$DEVICE/$f: run ./build.sh $DEVICE first" >&2; exit 1; }
done
for tool in xz sha256sum; do
  command -v "$tool" > /dev/null || { echo "$tool not found: install it first" >&2; exit 1; }
done
if [ "$DRY_RUN" -eq 0 ]; then
  command -v gh > /dev/null || { echo "gh not found: install the GitHub CLI (https://cli.github.com), then run: gh auth login" >&2; exit 1; }
  gh auth status > /dev/null 2>&1 || { echo "gh is not logged in: run: gh auth login" >&2; exit 1; }
fi

# The release is tagged at HEAD (gh --target), so the image has to be HEAD's: a clean tree, and a commit GitHub has.
# Untracked files count as changes: build.sh builds the image from the working tree, not from the commit.
VERSION=$(git -C "$SRC" describe --tags --always --dirty 2>/dev/null || echo unknown)
COMMIT=$(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)
PROBLEM=""
if [ "$COMMIT" = unknown ]; then
  PROBLEM="cannot tell which commit the image is from (not a git checkout, or git is missing)"
elif [ -n "$(git -C "$SRC" status --porcelain --untracked-files=all)" ]; then
  PROBLEM="uncommitted or untracked files in the working tree (see git status): the tag would not match the image. Commit them, or move them away (git stash -u also takes untracked files), and rebuild if the image was made with them"
elif [ -z "$(git -C "$SRC" branch -r --contains HEAD)" ]; then
  PROBLEM="HEAD ($COMMIT) is not on any remote branch: GitHub has no such commit to tag. Run git push first"
else
  # gh ignores --target for a tag that already exists, so an existing tag must already point at HEAD.
  # The last line is the peeled commit of an annotated tag (^{}), else the tag itself.
  EXISTING=$(git -C "$SRC" ls-remote origin "refs/tags/$TAG" "refs/tags/$TAG^{}" 2>/dev/null | tail -n 1 | cut -f1)
  if [ -n "$EXISTING" ] && [ "$EXISTING" != "$COMMIT" ]; then
    PROBLEM="tag $TAG already exists on GitHub at $EXISTING, not at HEAD ($COMMIT): pick another TAG"
  fi
fi
if [ -n "$PROBLEM" ]; then
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "warning: a real run would refuse to publish: $PROBLEM" >&2
  else
    echo "refusing to publish: $PROBLEM" >&2
    exit 1
  fi
fi

echo "== packaging $DEVICE into $DIST"
rm -rf "$DIST"
mkdir -p "$DIST"
cp "$OUT/boot.img" "$OUT/vbmeta.img" "$DIST/"
echo "== rootfs.img -> rootfs.img.xz (xz on all cores, a few minutes)"
xz -T0 -v -c "$OUT/rootfs.img" > "$DIST/rootfs.img.xz"
[ "$(wc -c < "$DIST/rootfs.img.xz")" -lt 2147483648 ] \
  || { echo "rootfs.img.xz is 2 GiB or more: GitHub does not take a release file that large" >&2; exit 1; }
(cd "$DIST" && sha256sum boot.img rootfs.img.xz vbmeta.img > SHA256SUMS)

OPTIONS=$OUT/build-options.txt
{
  printf 'Prebuilt revive image.\n\n'
  printf -- '- Device: %s\n' "$DEVICE"
  printf -- '- Date: %s\n' "$DATE"
  printf -- '- Version: %s (commit %s)\n' "$VERSION" "$COMMIT"
  for name in APPS LOCALES; do
    if [ -f "$OPTIONS" ] && grep -q "^$name=" "$OPTIONS"; then
      printf -- '- %s: %s\n' "$name" "$(sed -n "/^$name=/{s///p;q;}" "$OPTIONS")"
    fi
  done
  cat <<'EOF'

**Flashing erases everything on the phone**, and Android is gone until you reflash the stock firmware.

Download all four files into one folder and
[unlock the bootloader](https://github.com/shrec/LinuxPhone#unlock-the-bootloader) first. Then run this in that
folder. `SHA256SUMS` covers the `.xz`, which `unxz` removes, so check before you unpack:

```sh
sha256sum -c SHA256SUMS
unxz rootfs.img.xz
fastboot reboot bootloader
fastboot flash --slot=all vbmeta vbmeta.img
fastboot flash --slot=all boot   boot.img
fastboot flash userdata          rootfs.img
fastboot reboot
```
EOF
} > "$DIST/release-notes.md"

FILES=(boot.img rootfs.img.xz vbmeta.img SHA256SUMS)
GH=(gh release create "$TAG" "${FILES[@]}" --target "$COMMIT" --notes-file release-notes.md)

echo "== release $TAG: files to upload (in $DIST)"
for f in "${FILES[@]}"; do
  printf '   %-14s %s bytes\n' "$f" "$(wc -c < "$DIST/$f")"
done

if [ "$DRY_RUN" -eq 1 ]; then
  echo "== dry run: release notes ($DIST/release-notes.md)"
  cat "$DIST/release-notes.md"
  echo "== dry run: nothing uploaded. In $DIST this would run:"
  printf ' %q' "${GH[@]}"
  echo
  exit 0
fi

cd "$DIST"
"${GH[@]}"
echo "== published $TAG"
