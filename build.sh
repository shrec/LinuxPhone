#!/bin/bash
# Build a flashable image for one phone:  ./build.sh <device>   (see devices/)
# Output: out/<device>/{boot.img,rootfs.img,vbmeta.img}
set -euo pipefail
DEVICE=${1:?usage: ./build.sh <device>  — one of: $(ls "$(dirname "$0")/devices")}
SRC=$(cd "$(dirname "$0")" && pwd)
[ -f "$SRC/devices/$DEVICE/device.conf" ] || { echo "unknown device: $DEVICE" >&2; exit 1; }

# On the host: re-run inside the build container. Work happens on a Docker volume
# (a Windows/macOS bind mount can't hold device nodes or Linux permissions).
if [ ! -f /.dockerenv ]; then
  export MSYS_NO_PATHCONV=1                                # Git Bash: don't rewrite /src, /work
  HOST_SRC=$(cd "$SRC" && (pwd -W 2>/dev/null || pwd))     # Git Bash: D:/... form for Docker
  # APPS=android needs the Android Translation Layer stage (tools/atl). Same precedence as below:
  # the environment, else device.conf (the default APPS has no android). The ATL build is native
  # arm64 under qemu and takes hours the first time; it is skipped while out/atl matches the pins.
  if [ -n "${APPS+x}" ]; then HOST_APPS=$APPS; else HOST_APPS=$(. "$SRC/devices/$DEVICE/device.conf"; printf %s "${APPS-}"); fi
  case " $HOST_APPS " in
    *" android "*)
      ATL=$SRC/out/atl
      # pins, then one `patch <name>@<sha256 prefix>` line per local patch (same lines as build-atl.sh's versions.txt)
      atl_pins() {
        tr -d '\r' < "$SRC/tools/atl/build-atl.sh" | awk '$1=="get" && NF==4 {print $2, $4}'
        for p in "$SRC"/tools/atl/patches/*.patch; do
          [ -f "$p" ] || continue
          echo "patch $(basename "$p")@$(sha256sum "$p" | cut -c1-16)"
        done
      }
      if [ ! -f "$ATL/atl-stage.tar.gz" ] || [ ! -s "$ATL/runtime-packages.txt" ] || [ ! -f "$ATL/versions.txt" ] \
         || [ "$(tr -d '\r' < "$ATL/versions.txt" | awk '{print $1, $2}')" != "$(atl_pins)" ]; then
        echo "== Android Translation Layer (tools/atl; the first build takes hours)"
        mkdir -p "$ATL"; rm -f "$ATL/atl-stage.tar.gz" "$ATL/runtime-packages.txt" "$ATL/versions.txt"
        docker build --platform linux/arm64 -t revive-atl "$HOST_SRC/tools/atl"
        docker run --rm --platform linux/arm64 -v revive-atl-work:/work -v "$HOST_SRC/out/atl:/out" revive-atl
      fi ;;
  esac
  docker build -t linuxphone-build "$HOST_SRC"
  exec docker run --rm --privileged \
    -v "$HOST_SRC:/src" -v linuxphone-work:/work \
    -e SLIM_DOCS -e LOCALES -e APPS -e ZRAM_PERCENT \
    linuxphone-build /src/build.sh "$DEVICE"
fi

# Build options (README "Build options"): the environment beats device.conf, which beats the default.
for v in SLIM_DOCS LOCALES APPS ZRAM_PERCENT; do [ -z "${!v+x}" ] || printf -v "ENV_$v" %s "${!v}"; done
. "$SRC/devices/$DEVICE/device.conf"
for v in SLIM_DOCS LOCALES APPS ZRAM_PERCENT; do e=ENV_$v; [ -z "${!e+x}" ] || printf -v "$v" %s "${!e}"; done
SLIM_DOCS=${SLIM_DOCS:-1}
LOCALES=${LOCALES:-en ka}
APPS=${APPS-firefox calls chats contacts calculator clocks editor viewer files camera}   # APPS="" = minimal image
ZRAM_PERCENT=${ZRAM_PERCENT:-50}                                                   # 0 = no zram swap
[[ $ZRAM_PERCENT =~ ^[0-9]+$ ]] || { echo "bad ZRAM_PERCENT: $ZRAM_PERCENT (a number, 0 = off)" >&2; exit 1; }
echo "== build options: SLIM_DOCS=$SLIM_DOCS LOCALES='$LOCALES' APPS='$APPS' ZRAM_PERCENT=$ZRAM_PERCENT"
# dpkg path filters go to mmdebstrap --dpkgopt, so they also stay in the image's /etc/dpkg/dpkg.cfg.d.
# Later rules win: each path-include comes after the path-exclude it carves out of.
DPKGOPTS=()
if [ "$SLIM_DOCS" = 1 ]; then
  for d in doc man info help; do DPKGOPTS+=("--dpkgopt=path-exclude=/usr/share/$d/*"); done
  DPKGOPTS+=("--dpkgopt=path-include=/usr/share/doc/*/copyright")   # licence compliance
fi
case " $LOCALES " in
  *" all "*) ;;
  *)
    DPKGOPTS+=("--dpkgopt=path-exclude=/usr/share/locale/*" "--dpkgopt=path-include=/usr/share/locale/locale.alias")
    for l in $LOCALES; do
      [[ $l =~ ^[A-Za-z0-9-]+$ ]] || { echo "bad LOCALES entry: $l" >&2; exit 1; }
      for g in "$l" "${l}_*" "${l}@*"; do DPKGOPTS+=("--dpkgopt=path-include=/usr/share/locale/$g/*"); done
    done ;;
esac
# Pinned shared .NET runtime for the optional `dotnet` bundle (framework-dependent MAUI apps, docs/PORTING-MAUI.md).
# To bump: take the new linux-arm64 runtime URL and sha512 from
# https://builds.dotnet.microsoft.com/dotnet/release-metadata/11.0/releases.json
DOTNET_RUNTIME_URL=https://builds.dotnet.microsoft.com/dotnet/Runtime/11.0.0/dotnet-runtime-11.0.0-linux-arm64.tar.gz
DOTNET_RUNTIME_SHA512=b624e647c72e8f62a0d186aa96aad1b113732e8c39f010be6f95ec026feb2633187e33f24c3af5168daaa1d9b4bb0bb9c396f6d172d18660b9673bb507fa9f45
# Each APPS bundle is exactly these packages; core packages stay in the --include list.
APP_PKGS=""; FIREFOX_STEP=""; ANDROID_HOOK=(); DOTNET_HOOK=(); BUILD_CAMERA=0
for a in $APPS; do
  case $a in
    firefox)
      APP_PKGS+=,firefox-esr,firefox-esr-mobile-config
      FIREFOX_STEP='[ ! -x /usr/local/sbin/revive-firefox-defaults ] || /usr/local/sbin/revive-firefox-defaults' ;;
    calls) APP_PKGS+=,gnome-calls,callaudiod ;;
    chats) APP_PKGS+=,chatty ;;
    contacts) APP_PKGS+=,gnome-contacts ;;
    calculator) APP_PKGS+=,gnome-calculator ;;
    clocks) APP_PKGS+=,gnome-clocks ;;
    editor) APP_PKGS+=,gnome-text-editor ;;
    viewer) APP_PKGS+=,loupe ;;
    files) APP_PKGS+=,portfolio-filemanager ;;
    # revive-camera (camera/, built below): PipeWire's camera through GStreamer into qml6glsink; jpegenc is in -good,
    # glupload in -gl. xdg-utils for the thumbnail (xdg-open -> Image Viewer). pipewire-libcamera is the camera node.
    # libcamera-ipa holds the software ISP's IPA module: without it libcamera says "Creating IPA for software ISP
    # failed", the cameras offer only raw Bayer and no app gets a picture (it came in with Snapshot before).
    camera) APP_PKGS+=,gstreamer1.0-qt6,gstreamer1.0-pipewire,gstreamer1.0-plugins-base,gstreamer1.0-plugins-good,gstreamer1.0-gl,xdg-utils,pipewire-libcamera,gstreamer1.0-libcamera,libcamera-ipa; BUILD_CAMERA=1 ;;
    android)
      # Android Translation Layer, built on the host by tools/atl (see the host block above).
      [ -f "$SRC/out/atl/atl-stage.tar.gz" ] && [ -s "$SRC/out/atl/runtime-packages.txt" ] \
        || { echo "android: out/atl/{atl-stage.tar.gz,runtime-packages.txt} missing" >&2; exit 1; }
      APP_PKGS+=,$(grep -v '^$' "$SRC/out/atl/runtime-packages.txt" | paste -sd,)
      # revive-android (tools/atl) runs apps in bubblewrap behind a filtered xdg-dbus-proxy; it is a Python 3 program:
      # the launcher and revive_android.py side by side in /usr/lib/revive/android, /usr/bin/revive-android a relative
      # symlink to the launcher (like revive-market below), revive_port.py in /usr/lib/revive
      APP_PKGS+=,bubblewrap,xdg-dbus-proxy,python3
      # revive-market (tools/market): the launcher and its modules (revive_market.py, nostr.py, ...) side by side in
      # /usr/lib/revive/market; the launcher is found through the /usr/bin symlink (it resolves its own path and
      # imports revive_market.py from there). The symlink is relative so it also works under any root.
      # tests: tools/market/test_install.py runs this text with SRC and $1 set.
      MARKET_INSTALL='mkdir -p "$1/usr/bin" "$1/usr/lib/revive/market" \
        && for f in revive-market revive_market.py nostr.py relay.py wot.py; do \
             tr -d "\r" < "$SRC/tools/market/$f" > "$1/usr/lib/revive/market/$f" || exit 1; done \
        && chmod 0644 "$1/usr/lib/revive/market/revive_market.py" "$1/usr/lib/revive/market/nostr.py" "$1/usr/lib/revive/market/relay.py" "$1/usr/lib/revive/market/wot.py" \
        && chmod 0755 "$1/usr/lib/revive/market/revive-market" \
        && mkdir -p "$1/usr/share/applications" \
        && tr -d "\r" < "$SRC/tools/market/revive-market.desktop" > "$1/usr/share/applications/revive-market.desktop" \
        && chmod 0644 "$1/usr/share/applications/revive-market.desktop" \
        && mkdir -p "$1/usr/share/icons/hicolor/scalable/apps" \
        && tr -d "\r" < "$SRC/market/icons/revive-market.svg" > "$1/usr/share/icons/hicolor/scalable/apps/revive-market.svg" \
        && chmod 0644 "$1/usr/share/icons/hicolor/scalable/apps/revive-market.svg" \
        && { [ ! -x "$1/usr/bin/gtk-update-icon-cache" ] || chroot "$1" gtk-update-icon-cache -f -q /usr/share/icons/hicolor; } \
        && ln -sfn ../lib/revive/market/revive-market "$1/usr/bin/revive-market"'
      # tr -d '\r': a CRLF checkout on a Windows host must not break the #! line
      ANDROID_HOOK=(--customize-hook="tar -C \"\$1\" --no-same-owner --no-overwrite-dir -xzf \"$SRC/out/atl/atl-stage.tar.gz\" \
        && chroot \"\$1\" ldconfig" \
        --customize-hook="mkdir -p \"\$1/usr/bin\" \"\$1/usr/lib/revive/android\" \
        && for f in revive-android revive_android.py; do \
             tr -d '\r' < \"$SRC/tools/atl/\$f\" > \"\$1/usr/lib/revive/android/\$f\" || exit 1; done \
        && chmod 0755 \"\$1/usr/lib/revive/android/revive-android\" \
        && chmod 0644 \"\$1/usr/lib/revive/android/revive_android.py\" \
        && ln -sfn ../lib/revive/android/revive-android \"\$1/usr/bin/revive-android\" \
        && tr -d '\r' < \"$SRC/tools/revive-port/revive-port.py\" > \"\$1/usr/lib/revive/revive_port.py\" && chmod 0644 \"\$1/usr/lib/revive/revive_port.py\"" \
        --customize-hook="SRC=\"$SRC\"; $MARKET_INSTALL") ;;
    dotnet)
      # Shared .NET runtime in /usr/lib/dotnet. The download is cached on the /work volume and
      # checked against the pinned sha512 every build; a mismatch stops the build.
      DOTNET_TGZ=/work/${DOTNET_RUNTIME_URL##*/}
      if ! { [ -f "$DOTNET_TGZ" ] && echo "$DOTNET_RUNTIME_SHA512  $DOTNET_TGZ" | sha512sum -c --quiet -; } 2>/dev/null; then
        curl -fsSL "$DOTNET_RUNTIME_URL" -o "$DOTNET_TGZ"
        echo "$DOTNET_RUNTIME_SHA512  $DOTNET_TGZ" | sha512sum -c --quiet - \
          || { rm -f "$DOTNET_TGZ"; echo "dotnet: sha512 mismatch for $DOTNET_RUNTIME_URL" >&2; exit 1; }
      fi
      # Native deps of the runtime. libicu comes in through Qt (libqt6core6t64), so it is not named here
      # (its package name changes with every ICU release); the hook fails the build if it is ever missing.
      APP_PKGS+=,libssl3t64,zlib1g,libstdc++6
      DOTNET_HOOK=(--customize-hook="mkdir -p \"\$1/usr/lib/dotnet\" \"\$1/etc/dotnet\" \
        && tar -xzf \"$DOTNET_TGZ\" -C \"\$1/usr/lib/dotnet\" --no-same-owner \
        && ln -sfn /usr/lib/dotnet/dotnet \"\$1/usr/bin/dotnet\" \
        && printf '/usr/lib/dotnet\n' > \"\$1/etc/dotnet/install_location\" \
        && { ls \"\$1\"/usr/lib/*/libicuuc.so.* >/dev/null 2>&1 || { echo 'dotnet: libicu missing from the image' >&2; exit 1; }; }") ;;
    # The Debian tor package; its systemd service listens on 127.0.0.1:9050 by default, which is what
    # `revive-market --tor` connects to (docs/MARKET.md). Nothing else is configured.
    tor) APP_PKGS+=,tor ;;
    *) echo "unknown APPS bundle: $a (firefox calls chats contacts calculator clocks editor viewer files camera android dotnet tor)" >&2; exit 1 ;;
  esac
done
# revive-update (tools/update, docs/UPDATES.md) is on every image: the launcher and revive_update.py side by side in
# /usr/lib/revive/update, /usr/sbin/revive-update a relative symlink to the launcher (like revive-market above, so it also
# works under any root). It needs python3, btrfs-progs and gdisk (sgdisk), which the --include list below names, util-linux
# (unshare, mount, blockdev: part of every Debian image) and qbootctl, which a device's PACKAGES name. The rootfs/ units
# revive-boot-ok.timer and revive-boot-ok.service mark a boot good a minute after boot. The rootfs cannot carry
# /boot/revive/boot.img (the boot image is made after it): phase 3 does that. Until then an update copies the boot
# partition of the running slot.
# tests: tools/update/test_revive_update.py runs this text with SRC and $1 set.
UPDATE_INSTALL='mkdir -p "$1/usr/sbin" "$1/usr/lib/revive/update" \
  && for f in revive-update revive_update.py; do \
       tr -d "\r" < "$SRC/tools/update/$f" > "$1/usr/lib/revive/update/$f" || exit 1; done \
  && chmod 0755 "$1/usr/lib/revive/update/revive-update" \
  && chmod 0644 "$1/usr/lib/revive/update/revive_update.py" \
  && ln -sfn ../lib/revive/update/revive-update "$1/usr/sbin/revive-update"'
# Compressed swap in RAM (ZRAM_PERCENT): the package, its generator config and the sysctl are added together.
ZRAM_PKG=""; ZRAM_HOOK=()
if [ "$ZRAM_PERCENT" -gt 0 ]; then
  ZRAM_PKG=,systemd-zram-generator
  ZRAM_HOOK=(--customize-hook="mkdir -p \"\$1/etc/systemd\" \"\$1/etc/sysctl.d\"
    printf '[zram0]\nzram-size = ram * $ZRAM_PERCENT / 100\ncompression-algorithm = zstd\nswap-priority = 100\n' > \"\$1/etc/systemd/zram-generator.conf\"
    printf 'vm.swappiness=100\n' > \"\$1/etc/sysctl.d/99-revive-zram.conf\"")
fi
W=/work/$DEVICE; OUT=$SRC/out/$DEVICE; K=/work/linux-$KERNEL_TAG; D=$SRC/devices/$DEVICE
mkdir -p "$W" "$OUT"
KMAKE=(make -C "$K" O="$W/kbuild" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j"$(nproc)")

echo "== kernel $KERNEL_TAG"
[ -d "$K" ] || git clone --depth 1 --branch "$KERNEL_TAG" "$KERNEL_REPO" "$K"
# The tree under /work is cached between builds: restore it to the tag, then apply the device's
# kernel patches (devices/<name>/patches/*.patch) in name order. A patch that fails stops the build.
git -C "$K" reset -q --hard "$KERNEL_TAG"
git -C "$K" clean -qfd -- arch/arm64/boot/dts drivers include sound Documentation
for p in "$D"/patches/*.patch; do
  [ -e "$p" ] || continue
  git -C "$K" apply --whitespace=nowarn "$p"
  echo "applied $(basename "$p")"
done
# Boot logo: assets/logo.svg becomes the kernel's 224-colour framebuffer logo.
rsvg-convert "$SRC/assets/logo.svg" | pngtopnm | pnmquant 224 2>/dev/null | pamtopnm -plain \
  > "$K/drivers/video/logo/logo_linux_clut224.ppm"
"${KMAKE[@]}" "$KERNEL_DEFCONFIG"
cat "$SRC/devices/$DEVICE/kernel.config" >> "$W/kbuild/.config"
# userdata is btrfs (docs/UPDATES.md) and the initramfs carries no modules: btrfs must be built in.
KERNEL_FS_OPTS="CONFIG_BTRFS_FS=y"
for opt in $KERNEL_FS_OPTS; do echo "$opt" >> "$W/kbuild/.config"; done
"${KMAKE[@]}" olddefconfig
# Kconfig silently drops options whose dependencies are missing; catch that here.
{ grep '^CONFIG_' "$SRC/devices/$DEVICE/kernel.config"; for opt in $KERNEL_FS_OPTS; do echo "$opt"; done; } | while read -r opt; do
  grep -qx "$opt" "$W/kbuild/.config" || { echo "kernel option did not stick: $opt" >&2; exit 1; }
done
"${KMAKE[@]}" Image.gz dtbs modules

echo "== rootfs (Debian forky arm64)"
# ponytail: forky (testing) because buffyboard isn't in trixie; move to stable once it lands there.
R=$W/rootfs; rm -rf "$R"
# Files: the OS-wide overlay, then the device's own (devices/<name>/rootfs) on top.
mmdebstrap --mode=root --arch=arm64 --variant=minbase --components=main,non-free-firmware "${DPKGOPTS[@]}" \
  --include=systemd-sysv,udev,dbus,kmod,iproute2,openssh-server,sudo,kbd,nano,less,busybox-static,btrfs-progs,gdisk,python3,ca-certificates,buffyboard,iwd,wireless-regdb,systemd-resolved,systemd-timesyncd,dbus-user-session,foot,fonts-jetbrains-mono,hicolor-icon-theme,libgl1-mesa-dri,libegl1,qt6-qpa-plugins,qt6-wayland,qml6-module-qtquick,qml6-module-qtquick-window,phoc,layer-shell-qt,qml6-module-org-kde-layershell,qt6-svg-plugins,modemmanager,phosh-osk-stevia,libglib2.0-bin,grim,pipewire,pipewire-pulse,pipewire-alsa,wireplumber,alsa-utils,alsa-ucm-conf,polkitd,wlopm,qml6-module-qtquick-shapes,iio-sensor-proxy,bluez,librsvg2-common,wlr-randr${ZRAM_PKG}${APP_PKGS}${PACKAGES:+,$PACKAGES} \
  --customize-hook="for o in $SRC/rootfs $D/rootfs; do [ ! -d \$o ] || cp -r --no-preserve=mode,ownership \$o/. \"\$1\"/; done; chmod 755 \"\$1\"/usr/local/*bin/*" \
  --customize-hook="SRC=\"$SRC\"; $UPDATE_INSTALL" \
  "${ZRAM_HOOK[@]}" \
  "${ANDROID_HOOK[@]}" \
  "${DOTNET_HOOK[@]}" \
  --customize-hook='printf "revive (built %s) \\\\l\\n\\n" "$(date -u "+%F %H:%M UTC")" > "$1/etc/issue"' \
  --customize-hook="chroot \"\$1\" sh -ec '
      groupadd -f netdev  # minbase has no netdev group
      groupadd -f iio  # the IIO sensor files the udev rule 70-revive-iio.rules hands to this group
      useradd -m -s /bin/bash -G sudo,netdev,iio phone; echo phone:1234 | chpasswd
      rm -f /etc/ssh/ssh_host_*
      glib-compile-schemas /usr/share/glib-2.0/schemas
      $FIREFOX_STEP
      systemctl enable systemd-networkd systemd-resolved iwd usb-gadget revive-shell revive-boot-ok.timer ssh ModemManager modem-enable ${SERVICES:-}
      # The Debian qbootctl package ships qbootctl.service (WantedBy=multi-user.target, ExecStart=/usr/bin/qbootctl -m): it
      # marks EVERY boot successful, so a slot that does not work would never fall back to the old one (measured on the
      # Mi A2). Only revive-boot-ok (a minute after boot, if the shell is up; docs/UPDATES.md) may mark a slot good.
      # Masked after the enable above, since the Mi A2 lists qbootctl among its SERVICES.
      systemctl mask qbootctl.service
      systemctl disable getty@tty1'" \
  forky "$R" http://deb.debian.org/debian
"${KMAKE[@]}" modules_install INSTALL_MOD_PATH="$R/usr" INSTALL_MOD_STRIP=1

# Device firmware the phone's own partitions don't carry (e.g. ath10k's board/feature files).
if [ -n "${FIRMWARE_URL:-}" ]; then
  curl -fsSL "$FIRMWARE_URL" -o "$W/firmware.tar.gz"
  echo "$FIRMWARE_SHA512  $W/firmware.tar.gz" | sha512sum -c --quiet -
  tar -xzif "$W/firmware.tar.gz" -C "$R" --no-same-owner --wildcards 'usr/lib/firmware/*' \
    --transform 's,^usr/lib/firmware/postmarketos/,usr/lib/firmware/,' 2>/dev/null
fi
# Single files out of large firmware .debs (FIRMWARE_FROM_DEB="pkg:file,file ...").
for spec in ${FIRMWARE_FROM_DEB:-}; do
  pkg=${spec%%:*}
  (cd "$W" && rm -rf fwx "${pkg}"_*.deb && apt-get download -q "$pkg" && dpkg-deb -x "${pkg}"_*.deb fwx)
  for f in $(echo "${spec#*:}" | tr ',' ' '); do install -D -m 644 "$W/fwx/$f" "$R/$f"; done
done

echo "== revive-shell"
B=/work/sdk-forky
# Built under a temporary name and renamed only when complete, so an interrupted first build
# never leaves a broken cached chroot for later builds to reuse.
if [ ! -d "$B" ]; then
  rm -rf "$B.tmp"
  mmdebstrap --mode=root --arch=arm64 --variant=apt \
    --include=build-essential,cmake,qt6-base-dev,qt6-l10n-tools,qt6-tools-dev,qt6-declarative-dev,qt6-wayland-dev,qt6-wayland-private-dev,libwayland-dev,libudev-dev,libqrtr-dev forky "$B.tmp" http://deb.debian.org/debian
  mv "$B.tmp" "$B"
fi
cp /etc/resolv.conf "$B/etc/resolv.conf"
mount -t proc proc "$B/proc"; trap 'umount "$B/proc" 2>/dev/null || true' EXIT
chroot "$B" sh -ec 'apt-get -q update && apt-get -qy dist-upgrade >/dev/null
  apt-get -qy install libudev-dev libqrtr-dev qt6-l10n-tools qt6-tools-dev libtinyalsa-dev libdbus-1-dev libssl-dev >/dev/null'  # same Qt as the rootfs; the install also covers cached chroots
rm -rf "$B/src" "$B/out"; cp -r "$SRC/shell" "$B/src"
chroot "$B" sh -ec 'cmake -S /src -B /src/build -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build /src/build -j"$(nproc)"
  ctest --test-dir /src/build --output-on-failure
  DESTDIR=/out cmake --install /src/build --prefix /usr'
# revive-camera (camera/) is built in the same chroot, with GStreamer's headers; its test runs here too.
if [ "$BUILD_CAMERA" = 1 ]; then
  chroot "$B" sh -ec 'apt-get -qy install pkg-config libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev >/dev/null'
  rm -rf "$B/camera-src" "$B/camera-out"; cp -r "$SRC/camera" "$B/camera-src"
  chroot "$B" sh -ec 'cmake -S /camera-src -B /camera-src/build -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build /camera-src/build -j"$(nproc)"
    ctest --test-dir /camera-src/build --output-on-failure
    DESTDIR=/camera-out cmake --install /camera-src/build --prefix /usr'
fi
# diag-router answers the modem's DIAG channel; without it the modem dies every ~18 s (see device.conf).
if [ -n "${DIAG_ROUTER_REF:-}" ]; then
  DG=/work/diag
  [ -d "$DG/.git" ] || git clone https://github.com/linux-msm/diag "$DG"
  git -C "$DG" cat-file -e "$DIAG_ROUTER_REF^{commit}" 2>/dev/null || git -C "$DG" fetch origin
  git -C "$DG" checkout -q "$DIAG_ROUTER_REF"
  rm -rf "$B/diag-src"; cp -r "$DG" "$B/diag-src"
  chroot "$B" sh -ec 'make -C /diag-src diag-router HAVE_LIBUDEV=1 HAVE_LIBQRTR=1 -j"$(nproc)"'
fi
# q6voiced starts the ADSP voice stream while a call is up (call audio through q6voice, see device.conf).
if [ -n "${Q6VOICED_REF:-}" ]; then
  QV=/work/q6voiced
  [ -d "$QV/.git" ] || git clone https://gitlab.com/postmarketOS/q6voiced.git "$QV"
  git -C "$QV" cat-file -e "$Q6VOICED_REF^{commit}" 2>/dev/null || git -C "$QV" fetch origin
  git -C "$QV" checkout -q "$Q6VOICED_REF"
  rm -rf "$B/q6voiced-src"; cp -r "$QV" "$B/q6voiced-src"
  chroot "$B" sh -ec 'cc -O2 -o /q6voiced-src/q6voiced /q6voiced-src/q6voiced.c $(pkg-config --cflags --libs dbus-1) -ltinyalsa'
fi
umount "$B/proc"; trap - EXIT
cp -a "$B/out/." "$R/"
[ -z "${DIAG_ROUTER_REF:-}" ] || install -D -m 755 "$B/diag-src/diag-router" "$R/usr/bin/diag-router"
[ -z "${Q6VOICED_REF:-}" ] || install -D -m 755 "$B/q6voiced-src/q6voiced" "$R/usr/bin/q6voiced"
if [ "$BUILD_CAMERA" = 1 ]; then
  # CMake skips camera/ without GStreamer or Qt Quick: a camera bundle without the app must stop the build.
  [ -x "$B/camera-out/usr/bin/revive-camera" ] \
    || { echo "revive-camera was not built (GStreamer or Qt Quick missing in the build chroot?)" >&2; exit 1; }
  cp -a "$B/camera-out/." "$R/"
  # The desktop entry and the icon, like the Market's; tr -d '\r' so a CRLF checkout on a Windows host cannot break them.
  install -d "$R/usr/share/applications" "$R/usr/share/icons/hicolor/scalable/apps"
  tr -d '\r' < "$SRC/camera/revive-camera.desktop" > "$R/usr/share/applications/revive-camera.desktop"
  tr -d '\r' < "$SRC/camera/icons/revive-camera.svg" > "$R/usr/share/icons/hicolor/scalable/apps/revive-camera.svg"
  chmod 0644 "$R/usr/share/applications/revive-camera.desktop" "$R/usr/share/icons/hicolor/scalable/apps/revive-camera.svg"
  [ ! -x "$R/usr/bin/gtk-update-icon-cache" ] || chroot "$R" gtk-update-icon-cache -f -q /usr/share/icons/hicolor
fi

echo "== initramfs"
# Mounts the rootfs by filesystem label, ignoring the root= the Android bootloader appends. The filesystem is
# btrfs: the boot slot (androidboot.slot_suffix) picks which root subvolume becomes / (docs/UPDATES.md).
I=$W/initramfs; rm -rf "$I"; mkdir -p "$I"/{bin,dev,proc,sys,root,top}
cp "$R/usr/bin/busybox" "$I/bin/"
# The kernel opens /dev/console for init before devtmpfs exists; without it init has no output.
mknod -m 600 "$I/dev/console" c 5 1
cat > "$I/init" <<'INIT'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
exec </dev/console >/dev/console 2>&1
# On failure keep the message on screen: if init exits, the kernel panics and the phone reboots.
fail() { echo "revive: $1"; while :; do sleep 3600; done; }
for i in $(seq 100); do ROOT=$(findfs LABEL=lp_root 2>/dev/null) && break; sleep 0.1; done
[ -n "$ROOT" ] || fail "rootfs (LABEL=lp_root) not found"
# Slot letter from the bootloader's androidboot.slot_suffix (_a -> a, _b -> b); the slot's subvolume from
# revive/slots on the top level of the filesystem ("a=root-1"). Anything missing or wrong: root-1.
SLOT=$(sed -n 's/.*androidboot\.slot_suffix=_\([ab]\).*/\1/p' /proc/cmdline)
NAME=root-1
if mount -t btrfs -o ro,subvolid=5 "$ROOT" /top; then
  if [ -n "$SLOT" ] && [ -f /top/revive/slots ]; then
    WANT=$(sed -n "s/^$SLOT=//p" /top/revive/slots | tr -d ' \r' | head -n 1)
    case $WANT in
      ""|.*|*[!A-Za-z0-9._-]*) [ -z "$WANT" ] || echo "revive: bad subvolume name '$WANT' in revive/slots" ;;
      *) if [ -d "/top/@revive/$WANT" ]; then NAME=$WANT; else echo "revive: subvolume @revive/$WANT does not exist"; fi ;;
    esac
  fi
  umount /top
else
  echo "revive: cannot read the top level of $ROOT"
fi
echo "revive: slot ${SLOT:-unknown}: mounting subvolume @revive/$NAME"
mount -t btrfs -o "rw,subvol=@revive/$NAME" "$ROOT" /root || fail "cannot mount subvolume @revive/$NAME of $ROOT"
umount /proc /sys; mount --move /dev /root/dev
exec switch_root /root /sbin/init
INIT
chmod +x "$I/init"
(cd "$I" && find . | cpio -o -H newc --quiet) > "$W/initramfs.cpio"

echo "== images"
KB=$W/kbuild/arch/arm64/boot
cat "$KB/Image.gz" "$KB/dts/$DTB.dtb" > "$W/Image.gz-dtb"
# shellcheck disable=SC2086
mkbootimg --kernel "$W/Image.gz-dtb" --ramdisk "$W/initramfs.cpio" --cmdline "$CMDLINE" \
  $BOOTIMG_ARGS -o "$OUT/boot.img"
rm -f "$W/rootfs.raw"
# userdata is btrfs (docs/UPDATES.md): subvolume @revive/root-1 is the system (with an empty /home), @home is
# /home, and the plain file revive/slots says which subvolume each boot slot mounts. mkfs.btrfs --rootdir
# builds this straight from a directory tree, with no loop mount, so it works in Docker without root tricks;
# --subvol turns an existing subdirectory of that tree into a subvolume, so the tree is arranged first.
# $R is only renamed (same filesystem, no copy) and so keeps every owner and mode; it is not used after this.
mkfs_help=$(mkfs.btrfs --help 2>&1 || true)
case $mkfs_help in
  *--subvol*) ;;
  *) echo "this mkfs.btrfs has no --subvol (btrfs-progs too old; the build container needs a newer one)" >&2; exit 1 ;;
esac
T=$W/btrfs-root; rm -rf "$T"; mkdir -p "$T/@revive" "$T/revive"
mv "$R" "$T/@revive/root-1"
mv "$T/@revive/root-1/home" "$T/@home"
mkdir "$T/@revive/root-1/home"      # the empty mount point for @home
chown --reference="$T/@home" "$T/@revive/root-1/home"
chmod --reference="$T/@home" "$T/@revive/root-1/home"
printf 'a=root-1\nb=root-1\n' > "$T/revive/slots"
truncate -s 3G "$W/rootfs.raw"
mkfs.btrfs -q -f -L lp_root --rootdir "$T" --subvol @revive/root-1 --subvol @home "$W/rootfs.raw"
rm -rf "$T"
img2simg "$W/rootfs.raw" "$OUT/rootfs.img"
# Empty AVB vbmeta with flags=2 (verification disabled), as `avbtool make_vbmeta_image --flags 2` makes.
python3 -c "import struct,sys; h=(b'AVB0'+struct.pack('>II',1,0)).ljust(120,b'\0')+struct.pack('>I',2); sys.stdout.buffer.write(h.ljust(4096,b'\0'))" > "$OUT/vbmeta.img"

for f in boot.img rootfs.img vbmeta.img; do [ -s "$OUT/$f" ] || { echo "missing $f" >&2; exit 1; }; done
ls -lh "$OUT"
