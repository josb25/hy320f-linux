#!/bin/bash
# Separate explicit-only V4L2-request/DRM PRIME player prototype. No deployment.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
WORK="${MPV_WORK:-/build/mpv-hdr}"
OUT="${OUT:-$ROOT/out/mpv-hdr}"
FFMPEG="${FFMPEG_PREFIX:-/build/ffmpeg/install/opt/hy320f-ffmpeg}"
[[ "$WORK" = /* && "$OUT" = /* && "$FFMPEG" = /* ]] || exit 2
if [ -f "$OUT/operator-decision.json" ]; then
    echo "Output has an operator decision; choose a new OUT directory" >&2
    exit 1
fi
mkdir -p "$WORK" "$OUT/lib"
mpv_commit=41f6a645068483470267271e1d09966ca3b9f413
placebo_commit=cee9b076f2c63104ccfd497fa79c39a867293ec4
if [ ! -d "$WORK/mpv/.git" ]; then
    git clone --depth 1 --branch v0.41.0 https://github.com/mpv-player/mpv.git "$WORK/mpv"
fi
if [ ! -d "$WORK/libplacebo/.git" ]; then
    git clone --depth 1 --branch v7.360.1 https://github.com/haasn/libplacebo.git "$WORK/libplacebo"
fi
test "$(git -C "$WORK/mpv" rev-parse HEAD)" = "$mpv_commit"
test "$(git -C "$WORK/libplacebo" rev-parse HEAD)" = "$placebo_commit"
for patch in "$HERE"/0001-separate-v4l2request-device.patch "$HERE"/0002-optin-bt2390-lut.patch; do
    if git -C "$WORK/mpv" apply --check "$patch" 2>/dev/null; then
        git -C "$WORK/mpv" apply "$patch"
    else
        git -C "$WORK/mpv" apply --reverse --check "$patch"
    fi
done
cmp "$HERE/bt2390-lut.h" "$WORK/mpv/video/out/gpu/bt2390-lut.h"
python3 - "$WORK" "$FFMPEG" <<'PY'
from pathlib import Path
import sys
b,ff=map(Path,sys.argv[1:]);pc=b/'ffmpeg-pc';pc.mkdir(exist_ok=True)
for f in (ff/'lib/pkgconfig').glob('*.pc'):
    (pc/f.name).write_text(f.read_text().replace('/opt/hy320f-ffmpeg',str(ff)))
paths=[str(pc),str(b/'placebo-prefix/lib/aarch64-linux-gnu/pkgconfig'),str(b/'placebo-prefix/lib/pkgconfig'),'/usr/lib/aarch64-linux-gnu/pkgconfig','/usr/share/pkgconfig']
(b/'aarch64.ini').write_text("""[binaries]
c = 'aarch64-linux-gnu-gcc'
cpp = 'aarch64-linux-gnu-g++'
ar = 'aarch64-linux-gnu-ar'
strip = 'aarch64-linux-gnu-strip'
pkg-config = 'pkg-config'
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'cortex-a53'
endian = 'little'
[properties]
needs_exe_wrapper = true
pkg_config_libdir = """+repr(paths)+"""
[built-in options]
c_link_args = ['-Wl,-rpath-link,"""+str(ff/'lib')+"""', '-Wl,-rpath,/opt/hy320f-ffmpeg/lib']
""")
PY
meson setup "$WORK/placebo-build" "$WORK/libplacebo" \
    --cross-file "$WORK/aarch64.ini" --prefix "$WORK/placebo-prefix" \
    --wrap-mode=nodownload --buildtype=release -Ddefault_library=static \
    -Dauto_features=disabled -Dvulkan=disabled -Dopengl=disabled \
    -Dglslang=disabled -Dshaderc=disabled -Dlcms=disabled -Ddovi=disabled \
    -Dlibdovi=disabled -Dtests=false -Ddemos=false
ninja -C "$WORK/placebo-build" -j4
meson install -C "$WORK/placebo-build"
python3 - "$WORK/placebo-prefix/lib/pkgconfig/libplacebo.pc" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1]);s=p.read_text()
if ' -lstdc++' not in s:
    s=s.replace('-lplacebo -lm','-lplacebo -lstdc++ -lm')
    p.write_text(s)
PY
meson setup "$WORK/mpv-build" "$WORK/mpv" --cross-file "$WORK/aarch64.ini" \
    --prefix /opt/hy320f-mpv --wrap-mode=nodownload --buildtype=release \
    -Dauto_features=disabled -Dlibmpv=false -Dcplayer=true -Dgl=enabled \
    -Degl=enabled -Degl-wayland=enabled -Dwayland=enabled -Ddrm=enabled \
    -Dgbm=enabled -Dlua=disabled -Dmanpage-build=disabled
ninja -C "$WORK/mpv-build" -j4
meson install -C "$WORK/mpv-build" --destdir "$WORK/install"
install -m755 "$WORK/install/opt/hy320f-mpv/bin/mpv" "$OUT/mpv-hdr"
cp -L /usr/lib/aarch64-linux-gnu/libdisplay-info.so.2 "$OUT/lib/libdisplay-info.so.2"
cp "$ROOT/tools/hdr/"{gpu-reference,benchmark-gpu,compare-gpu-frame}.py "$OUT/"

cp "$WORK/aarch64.ini" "$OUT/"
sha256sum "$OUT/mpv-hdr" "$HERE/"*.patch
