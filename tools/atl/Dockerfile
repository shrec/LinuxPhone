# Build environment for the Android Translation Layer (ATL) stack, run by tools/atl/build-atl.sh.
# Same Debian release as the revive rootfs (forky), so the libraries it links are the ones the phone gets.
# Built and run with --platform linux/arm64: art_standalone only builds natively.
FROM debian:forky
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends git ca-certificates build-essential autoconf automake libtool \
  meson ninja-build pkg-config cmake default-jdk-headless python-is-python3 zip unzip file \
  libasound2-dev libavcodec-dev libcap-dev libdrm-dev libglib2.0-dev libgtk-4-dev libgudev-1.0-dev \
  libopenxr-dev libportal-dev libportal-gtk4-dev libsqlite3-dev libwebkitgtk-6.0-dev libsecret-1-dev \
  libspeechd-dev libasm-java libgetopt-java \
  libegl-dev libgles-dev libbsd-dev libunwind-dev libelf-dev valgrind libicu-dev libssl-dev libexpat1-dev \
  liblz4-dev liblzma-dev zlib1g-dev
RUN apt-get update && apt-get install -y --no-install-recommends libvixl-dev   # art_standalone links -lvixl
RUN apt-get update && apt-get install -y --no-install-recommends libsdl2-dev libsndfile1-dev libswscale-dev libgtk4-layer-shell-dev   # libopensles + ATL meson deps
COPY build-atl.sh /usr/local/bin/build-atl.sh
COPY patches/ /usr/local/share/atl-patches/
ENTRYPOINT ["/bin/bash", "/usr/local/bin/build-atl.sh"]
