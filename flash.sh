#!/bin/bash
# Update a running phone without touching its buttons:
#   ./flash.sh <device> [--host user@ip] [--serial SERIAL] [--no-userdata] [--boot-only]
# Reboots the phone into fastboot over SSH, flashes boot (+ userdata), then `fastboot boot`s it.
# Only a fastboot device whose `getvar product` is in FASTBOOT_PRODUCTS (devices/<device>/device.conf)
# is ever written to or booted; every fastboot command uses `fastboot -s SERIAL`.
#   --serial       use this fastboot serial (still checked against FASTBOOT_PRODUCTS)
#   --boot-only    test-boot boot.img, write nothing
#   --no-userdata  keep the phone's data, only update the kernel
set -euo pipefail

usage() { echo "usage: ./flash.sh <device> [--host user@ip] [--serial SERIAL] [--no-userdata] [--boot-only]" >&2; exit 1; }

DEVICE=""
HOST="phone@172.16.42.1"
WANT_SERIAL=""
NO_USERDATA=0
BOOT_ONLY=0
while [ $# -gt 0 ]; do
  case "$1" in
    --host) [ $# -ge 2 ] || usage; HOST=$2; shift 2 ;;
    --serial) [ $# -ge 2 ] || usage; WANT_SERIAL=$2; shift 2 ;;
    --no-userdata) NO_USERDATA=1; shift ;;
    --boot-only) BOOT_ONLY=1; shift ;;
    -h|--help) usage ;;
    -*) echo "unknown option: $1" >&2; usage ;;
    *) [ -z "$DEVICE" ] || usage; DEVICE=$1; shift ;;
  esac
done
[ -n "$DEVICE" ] || usage

SRC=$(cd "$(dirname "$0")" && pwd)
OUT=$SRC/out/$DEVICE
BOOT=$OUT/boot.img
ROOTFS=$OUT/rootfs.img
VBMETA=$OUT/vbmeta.img
CONF=$SRC/devices/$DEVICE/device.conf

command -v fastboot > /dev/null || { echo "fastboot not found: install Android platform-tools" >&2; exit 1; }
[ -f "$CONF" ] || { echo "unknown device: $DEVICE" >&2; exit 1; }
for f in "$BOOT" "$ROOTFS" "$VBMETA"; do
  [ -f "$f" ] || { echo "missing $f: run ./build.sh $DEVICE first" >&2; exit 1; }
done

# The fastboot products this device reports. Without them nothing can be identified: refuse.
FASTBOOT_PRODUCTS=$(. "$CONF"; printf %s "${FASTBOOT_PRODUCTS-}")
if [ -z "$FASTBOOT_PRODUCTS" ]; then
  echo "devices/$DEVICE/device.conf has no FASTBOOT_PRODUCTS: refusing to flash a device it cannot identify." >&2
  echo "Add the product names 'fastboot getvar product' prints for this phone, e.g. FASTBOOT_PRODUCTS=\"name name_variant\"." >&2
  exit 1
fi

# On Windows a running adb server holds the USB device and breaks fastboot.
if command -v adb > /dev/null; then
  echo "== adb kill-server"
  adb kill-server > /dev/null 2>&1 || true
fi

# Serials of all fastboot devices, one per line.
fb_serials() { { fastboot devices 2> /dev/null || true; } | tr -d '\r' | awk 'NF { print $1 }'; }

# `fastboot -s SERIAL getvar product` prints "product: NAME" to stderr.
fb_product() {
  { fastboot -s "$1" getvar product 2>&1 || true; } | tr -d '\r' | sed -n 's/^product: *//p' | head -n 1
}

in_list() { # in_list WORD "newline separated list"
  case $'\n'"$2"$'\n' in *$'\n'"$1"$'\n'*) return 0 ;; esac
  return 1
}

# Serials (one per line) whose product is in FASTBOOT_PRODUCTS, skipping those in "$1" (newline list)
# and, with --serial, everything but that serial.
matching_serials() {
  local s p
  for s in $(fb_serials); do
    if in_list "$s" "${1-}"; then continue; fi
    if [ -n "$WANT_SERIAL" ] && [ "$s" != "$WANT_SERIAL" ]; then continue; fi
    p=$(fb_product "$s")
    if [ -n "$p" ]; then
      case " $FASTBOOT_PRODUCTS " in *" $p "*) echo "$s" ;; esac
    fi
  done
}

describe_connected() {
  local s
  for s in $(fb_serials); do
    echo "   $s (product: $(fb_product "$s"))" >&2
  done
}

# Pick exactly one of the serials in "$1"; stop when there are several.
SERIAL=""
choose() {
  local n
  n=$(printf '%s\n' "$1" | awk 'NF' | wc -l | tr -d ' ')
  if [ "$n" -gt 1 ]; then
    echo "several fastboot devices match $DEVICE (products: $FASTBOOT_PRODUCTS):" >&2
    printf '   %s\n' $1 >&2
    echo "Pass --serial SERIAL to pick one, or unplug the others." >&2
    exit 1
  fi
  SERIAL=$1
}

# SSH answers: a login or an authentication refusal both mean the phone is up.
ssh_up() {
  local msg
  msg=$(ssh -o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=accept-new "$HOST" true 2>&1) && return 0
  case "$msg" in
    *"Permission denied"*|*"Host key verification failed"*) return 0 ;;
  esac
  return 1
}

MATCH=$(matching_serials)
if [ -n "$MATCH" ]; then
  choose "$MATCH"
  echo "== phone already in fastboot"
else
  # A named serial that is connected but is another product must never be used.
  if [ -n "$WANT_SERIAL" ] && in_list "$WANT_SERIAL" "$(fb_serials)"; then
    echo "$WANT_SERIAL reports product '$(fb_product "$WANT_SERIAL")', not one of: $FASTBOOT_PRODUCTS" >&2
    exit 1
  fi
  # Devices already in fastboot do not match the product (else the branch above took them): they are left alone.
  # The wait below matches by product only, so a phone whose first product read failed is still found.
  BEFORE=$(fb_serials)
  if [ -n "$BEFORE" ]; then
    echo "== other fastboot devices are connected and will be left alone:"
    describe_connected
  fi
  if ssh_up; then
    echo "== rebooting $HOST into fastboot (sudo may ask for the phone password)"
    ssh -t "$HOST" sudo systemctl reboot --reboot-argument=bootloader || true
  else
    echo "== $HOST does not answer SSH"
    echo "   Put the phone into fastboot by hand: hold Power + Volume Down."
  fi
  echo "== waiting for a new fastboot device with product: $FASTBOOT_PRODUCTS"
  waited=0
  while :; do
    MATCH=$(matching_serials)
    [ -z "$MATCH" ] || break
    sleep 2
    waited=$((waited + 2))
    if [ "$waited" -eq 90 ]; then
      echo "   still no matching fastboot device after 90 s: hold Power + Volume Down on the phone"
    fi
  done
  choose "$MATCH"
  echo "== fastboot is up"
fi

echo "== using fastboot device $SERIAL (product: $(fb_product "$SERIAL"))"

if [ "$BOOT_ONLY" -eq 1 ]; then
  echo "== test boot (nothing is written)"
  fastboot -s "$SERIAL" boot "$BOOT"
else
  echo "== flash boot (all slots)"
  fastboot -s "$SERIAL" flash --slot=all boot "$BOOT"
  if [ "$NO_USERDATA" -eq 1 ]; then
    echo "== skipping userdata (--no-userdata)"
  else
    echo "== flash userdata (btrfs image: replaces everything on the phone, home included)"
    fastboot -s "$SERIAL" flash userdata "$ROOTFS"
  fi
  echo "== boot the flashed kernel"
  fastboot -s "$SERIAL" boot "$BOOT"
fi

echo "== waiting for the phone to answer SSH (up to 120 s)"
# Wall-clock deadline: each ssh_up can itself take up to its 5 s connect timeout.
deadline=$((SECONDS + 120))
while ! ssh_up; do
  if [ "$SECONDS" -ge "$deadline" ]; then
    echo "no SSH after 120 s: check the USB cable and 'usbinfo' on the phone; hold Power to retry"
    exit 1
  fi
  sleep 2
done
echo "booted: ssh $HOST"
