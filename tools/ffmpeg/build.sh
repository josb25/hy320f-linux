#!/bin/bash
# FFmpeg with the V4L2 request API hwaccels (Cedrus) for Kodi on the HY320F.
#
# Same FFmpeg release and sonames as Debian (9.0.2, libavcodec.so.63), so
# Debian's Kodi runs unchanged on these libraries via LD_LIBRARY_PATH.
# Patches: LibreELEC's v4l2-request set (pinned commit) plus
# 0001-v4l2request-internal-setup-for-kodi21.patch (Kodi 21 only accepts
# DRM-type or INTERNAL hw configs) and 0002-get-format-match-device-type.patch
# (ff_get_format() takes the config whose device type matches the caller's
# device, so a V4L2REQUEST device, e.g. Cobalt's, is not refused for the
# DRM-type config that comes first).
#
# Cross-builds in the hy320f-mainline WSL distro (Debian 13 with arm64
# multiarch: libdrm-dev:arm64 libudev-dev:arm64 libdav1d-dev:arm64
# zlib1g-dev:arm64 libbz2-dev:arm64 liblzma-dev:arm64). zlib is required:
# Kodi decodes its PNG textures (skins, icons) with FFmpeg's png decoder.
# Result: $WORK/install/opt/hy320f-ffmpeg -> /opt/hy320f-ffmpeg on the device.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-/build/ffmpeg}
VER=9.0.2
LE=01a57f984b2b798795d1698d3a4aa2c9de43db7e
LEURL=https://raw.githubusercontent.com/LibreELEC/LibreELEC.tv/$LE/packages/multimedia/ffmpeg/patches/v4l2-request
PREFIX=/opt/hy320f-ffmpeg

mkdir -p "$WORK" && cd "$WORK"
[ -f ffmpeg-$VER.tar.xz ] || wget -q https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz
for p in 0001-v4l2-request.patch 0002-v4l2-request-vc1.patch 0003-vc1-mpeg12-backports.patch; do
	[ -f le-$p ] || wget -q "$LEURL/$p" -O le-$p
done

rm -rf ffmpeg-$VER && tar xf ffmpeg-$VER.tar.xz && cd ffmpeg-$VER
for p in ../le-0001-v4l2-request.patch ../le-0002-v4l2-request-vc1.patch \
	 ../le-0003-vc1-mpeg12-backports.patch \
	 "$HERE"/0001-v4l2request-internal-setup-for-kodi21.patch \
	 "$HERE"/0002-get-format-match-device-type.patch; do
	patch -s -p1 < "$p"
done

export PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig
./configure --prefix=$PREFIX \
	--enable-cross-compile --arch=aarch64 --target-os=linux \
	--cross-prefix=aarch64-linux-gnu- --pkg-config=pkg-config \
	--enable-shared --disable-static --disable-doc --disable-debug \
	--enable-gpl --enable-libdrm --enable-libudev --enable-v4l2-request \
	--enable-libdav1d --enable-zlib --enable-bzlib --enable-lzma \
	--extra-ldflags="-Wl,-rpath,$PREFIX/lib" > ../configure.log
grep -E "v4l2_request|libudev|libdrm" ffbuild/config.mak | head -5
make -s -j"$(nproc)"
rm -rf "$WORK/install" && make -s install DESTDIR="$WORK/install"
ls "$WORK/install$PREFIX/lib"
