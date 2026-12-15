#!/bin/bash
# Build Cobalt 25 for HY320F and stage the /opt/cobalt-25 tree that
# tools/mkrootfs.sh installs (COBALT_DIR). Run in the build distro:
#
#   tools/cobalt/stage.sh
#
# Environment:
#   COBALT_SRC  Cobalt 25.lts.60 checkout (default: /root/cobalt-work/src)
#   EVERGREEN   Evergreen .crx for arm64 sbversion-16
#               (default: /root/cobalt-work/evergreen/cobalt_evergreen_5.60.2_arm64_sbversion-16_release.crx)
#   COBALT_DIR  output tree (default: /root/cobalt-work/stage/cobalt-25)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC=${COBALT_SRC:-/root/cobalt-work/src}
EVERGREEN=${EVERGREEN:-/root/cobalt-work/evergreen/cobalt_evergreen_5.60.2_arm64_sbversion-16_release.crx}
DST=${COBALT_DIR:-/root/cobalt-work/stage/cobalt-25}
OUTDIR=out/linux-arm64x11-egl_qa

# The repo's platform dir is the source of truth; upstream edits come from the patch.
cp -a "$HERE/arm64x11_egl/." "$SRC/starboard/linux/arm64x11_egl/"
if ! git -C "$SRC" apply --check -R "$HERE/cobalt-25.lts.60-hy320f.patch" 2>/dev/null; then
	git -C "$SRC" apply "$HERE/cobalt-25.lts.60-hy320f.patch"
fi

export PYTHONPATH="$SRC"
if ! [ -f "$SRC/$OUTDIR/build.ninja" ] || ! grep -q 'target_platform = "linux-arm64x11-egl"' "$SRC/$OUTDIR/args.gn" 2>/dev/null; then
	(cd "$SRC" && python3 cobalt/build/gn.py -p linux-arm64x11-egl -c qa --overwrite_args --no-check)
fi
ninja -C "$SRC/$OUTDIR" loader_app starboard/content/fonts:copy_font_data

mkdir -p "$DST/content"
aarch64-linux-gnu-strip -o "$DST/loader_app" "$SRC/$OUTDIR/loader_app"
rm -rf "$DST/content/fonts"
cp -a "$SRC/$OUTDIR/content/fonts" "$DST/content/fonts"

# Evergreen libcobalt.so + web content. A .crx is a zip with a header in
# front, which Python's zipfile reads as is.
if [ "${STAGE_LOADER_ONLY:-0}" = 1 ]; then
	echo "note: STAGE_LOADER_ONLY=1, skipping Evergreen .crx extraction"
elif [ ! -f "$DST/content/app/cobalt/lib/libcobalt.so" ]; then
	if [ -f "$EVERGREEN" ]; then
		mkdir -p "$DST/content/app/cobalt"
		python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' \
			"$EVERGREEN" "$DST/content/app/cobalt"
	else
		echo "note: $EVERGREEN missing, staged loader_app only"
	fi
fi

echo "staged $DST ($(du -sh "$DST" | cut -f1))"
