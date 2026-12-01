#!/bin/bash
# Builds the Android Translation Layer (ATL) stack inside the tools/atl image (arm64, native or qemu).
# Run by build.sh:  docker run --rm --platform linux/arm64 -v revive-atl-work:/work -v <repo>/out/atl:/out revive-atl
# Output in /out: atl-stage.tar.gz (files to extract into / of the rootfs), runtime-packages.txt
# (Debian packages those files need at run time), versions.txt (what was built: name, pin, commit).
# Pins: the `get <name> <url> <pin>` lines below are the single source; build.sh reads them too.
# Resumable: /work is a Docker volume, each finished component leaves a marker there named after its commit.
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive
J=$(nproc)
W=/work; S=$W/stage
# Local patches (tools/atl/patches, copied into the image) are part of what was built: they join the pins.
PATCH_FILES=(); PATCH_LINES=""
for p in /usr/local/share/atl-patches/*.patch; do
  [ -f "$p" ] || continue
  PATCH_FILES+=("$p")
  PATCH_LINES+="patch $(basename "$p")@$(sha256sum "$p" | cut -c1-16)"$'\n'
done
PATCH_LINES=${PATCH_LINES%$'\n'}
PATCH_KEY=$(printf '%s' "$PATCH_LINES" | sha256sum | cut -c1-16)   # keys the ATL done marker on the patches' content
# A changed pin or patch invalidates the whole stage: start it over, so no file of an old version stays behind and
# every component is rebuilt against the new ones (sources and build trees are kept, so it is incremental).
PINS=$(grep -E '^get ' "$0"; printf '%s' "$PATCH_LINES")
if [ "$(cat $W/pins 2>/dev/null)" != "$PINS" ]; then rm -rf $S $W/.done-*; mkdir -p $W; printf '%s\n' "$PINS" > $W/pins; fi
mkdir -p $W/src $S; cd $W/src
cp -a $S/. /   # the container is --rm: restore what earlier runs installed (finished components are marked on /work)
: > $W/versions.txt
get() {   # get <dir> <git url> <tag or commit>
  [ -d "$1" ] || git clone "$2" "$1"
  git -C "$1" cat-file -e "$3^{commit}" 2>/dev/null || git -C "$1" fetch -q --tags origin
  git -C "$1" checkout -q "$3"
  echo "$1 $3 $(git -C "$1" rev-parse HEAD)" >> $W/versions.txt
}
done_mark() { echo "$W/.done-$1-$(git -C "$1" rev-parse HEAD)"; }   # done_mark <component>: marker file for its pinned commit
both() { "$@"; DESTDIR=$S "$@"; }   # install into the container (for the next component) and into the stage

get wolfssl https://github.com/wolfSSL/wolfssl.git v5.8.2-stable
if [ ! -f "$(done_mark wolfssl)" ]; then
  cd wolfssl; autoreconf -i
  # A git checkout makes wolfSSL build with -Werror, and 5.8.2 trips GCC 15 (stringop-truncation): turn that off.
  ./configure --prefix=/usr ac_cv_vcs_checkout=no ac_cv_warnings_as_errors=no --enable-shared --disable-opensslall --disable-opensslextra --enable-aescbc-length-checks \
    --enable-curve25519 --enable-ed25519 --enable-ed25519-stream --enable-oldtls --enable-base64encode --enable-tlsx \
    --enable-scrypt --disable-examples --enable-crl --enable-jni --enable-sessioncerts
  make -j$J; make install; make DESTDIR=$S install; cd ..; touch "$(done_mark wolfssl)"
fi
get bionic_translation https://gitlab.com/android_translation_layer/bionic_translation.git 6253dec7f24a57a94039a088cb436d880e92e3be
if [ ! -f "$(done_mark bionic_translation)" ]; then
  rm -rf bionic_translation/b
  meson setup --prefix=/usr bionic_translation/b bionic_translation; meson compile -C bionic_translation/b
  both meson install -C bionic_translation/b; touch "$(done_mark bionic_translation)"
fi
get art_standalone https://gitlab.com/android_translation_layer/art_standalone.git 381138f574985b593eaaa64ad5660cfc4040d4b4
AM=(make -C art_standalone ____LIBDIR=lib/aarch64-linux-gnu)
[ -f "$(done_mark art_standalone)" ] || { "${AM[@]}" -j$J ____PREFIX=/usr; touch "$(done_mark art_standalone)"; }
# Its Makefile has no DESTDIR: install into the stage by prefix (the .pc file, built for /usr, is copied as is).
if [ ! -f "$(done_mark art_standalone)-staged" ]; then
  "${AM[@]}" ____PREFIX=$S/usr install; touch "$(done_mark art_standalone)-staged"
fi
cp -a $S/. /   # the stage is what the next components build against
get libopensles-standalone https://gitlab.com/android_translation_layer/libopensles-standalone.git c6982620c7dadeb90220b23c575b25eeffda765f
if [ ! -f "$(done_mark libopensles-standalone)" ]; then
  rm -rf libopensles-standalone/b
  meson setup --prefix=/usr libopensles-standalone/b libopensles-standalone; meson compile -C libopensles-standalone/b
  both meson install -C libopensles-standalone/b; touch "$(done_mark libopensles-standalone)"
fi
[ ! -d android_translation_layer ] || git -C android_translation_layer reset -q --hard   # tracked files back to the pin (an untracked b/ stays)
get android_translation_layer https://gitlab.com/android_translation_layer/android_translation_layer.git b87f0455fda749b8138eba52dee45e0105861656
# Local patches (not upstream yet), applied in name order; one that does not apply fails the build.
for p in "${PATCH_FILES[@]}"; do
  git -C android_translation_layer apply "$p"
done
printf '%s\n' "$PATCH_LINES" | sed '/^$/d' >> $W/versions.txt
if [ ! -f "$(done_mark android_translation_layer)-$PATCH_KEY" ]; then
  rm -rf android_translation_layer/b
  meson setup --prefix=/usr android_translation_layer/b android_translation_layer \
    -Dasm_jar_path=/usr/share/java/asm.jar -Dasm_tree_jar_path=/usr/share/java/asm-tree.jar \
    -Dgetopt_jar_path=/usr/share/java/gnu-getopt.jar
  meson compile -C android_translation_layer/b
  both meson install -C android_translation_layer/b; touch "$(done_mark android_translation_layer)-$PATCH_KEY"
fi

# Runtime packages: every library the staged ELF files resolve (ldd, with the stage's own library
# directories on the path, e.g. the art dir), minus what the stage provides, mapped to its Debian package.
set +x
LP=$(find $S -type f -name '*.so*' -printf '%h\n' | sort -u | paste -sd:)
find $S -type f \( -perm -u+x -o -name '*.so*' \) -print0 | while IFS= read -r -d '' f; do
  LD_LIBRARY_PATH=$LP ldd "$f" 2>/dev/null || true
done | awk '/not found/ { print "ldd: not found: " $1 > "/dev/stderr" }
            $2 == "=>" && $3 ~ /^\// { print $3; next }
            $1 ~ /^\// { print $1 }' | sort -u | while read -r lib; do
  if [[ $lib == $S/* || -e $S$lib ]]; then continue; fi   # provided by the stage itself
  real=$(readlink -f "$lib")
  if owner=$(dpkg -S "$real" 2>/dev/null); then
    echo "$owner" | sed 's/: [^ ]*$//' | tr ',' '\n' | tr -d ' ' | sed 's/:.*//'
  else
    echo "no Debian package owns $lib" >&2
  fi
done | sort -u > $W/runtime-packages.txt
set -x
[ -s $W/runtime-packages.txt ]

tar --owner=0 --group=0 -C $S -czf $W/atl-stage.tar.gz .
cp $W/runtime-packages.txt /out/runtime-packages.txt
cp $W/atl-stage.tar.gz /out/atl-stage.tar.gz
cp $W/versions.txt /out/versions.txt   # last: build.sh treats out/atl as complete only when this matches the pins
echo ATL_BUILD_DONE
