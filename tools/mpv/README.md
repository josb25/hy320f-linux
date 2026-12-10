# Separate mpv HDR prototype

This is an explicit-only V4L2-request / DRM PRIME device-selection experiment.
The system player, custom FFmpeg installation and system libraries stay intact.
The bounded test wrapper accepts only the hash-pinned grayscale fixture and
keeps hardware software-fallback disabled.

Upstream mpv v0.41.0 creates a non-copying decoder device by requesting an
AVHWDeviceContext with the decoder's device type from the video output.
The DRM PRIME renderer exposes a DRM context; the patched FFmpeg decoder
uses V4L2REQUEST. This explains the observed pre-playback device-selection
failure despite successful v4l2request-copy decoding and GPU rendering.

The patch keeps the renderer's DRM context and creates a separate decoder
context only for explicitly selected v4l2request with DRM PRIME input and
an existing DRM renderer context. Autoprobe and other backends are unchanged.
No unrelated AVHWDeviceContext is cast or substituted for the decoder type.

Sources:
* [mpv decoder selection](https://raw.githubusercontent.com/mpv-player/mpv/v0.41.0/video/decode/vd_lavc.c)
* [mpv DRM PRIME renderer](https://raw.githubusercontent.com/mpv-player/mpv/v0.41.0/video/out/hwdec/hwdec_drmprime.c)

Pinned source commits:
* mpv v0.41.0: 41f6a645068483470267271e1d09966ca3b9f413
* libplacebo v7.360.1: cee9b076f2c63104ccfd497fa79c39a867293ec4

The prototype links its own static libplacebo (GPU backends disabled) and uses
mpv's existing OpenGL renderer. Its build requires meson, ninja-build,
g++-aarch64-linux-gnu, libegl-dev:arm64, libgbm-dev:arm64,
libwayland-dev:arm64, libwayland-bin:amd64, libxkbcommon-dev:arm64,
libass-dev:arm64, libdisplay-info-dev:arm64, libvulkan-dev:arm64,
wayland-protocols, python3-jinja2 and libfast-float-dev in the WSL builder.
It uses the existing custom FFmpeg headers/libraries, not Debian's FFmpeg.

Run `bash tools/mpv/build.sh` inside the existing WSL builder. Sources/builds
stay under /build/mpv-hdr. The build does not contact the projector. Packaging
must use the Meson DESTDIR installation to strip build-time RUNPATH entries;
copy the installed executable and private libdisplay-info.so.2 into a separate
output directory. Runtime artifacts and exact hashes are recorded in
out/mpv-hdr/test-plan.json. Do not overwrite a pending approved artifact set.

A normal RGB Debian desktop is required for the test. First verify every
artifact hash, run ldd with the private library path and check --version and
--list-options. Stop on missing libraries. Then run the bounded wrapper with
--decode v4l2request, --mpv pointing to the separate executable and
--library-dir pointing to its private lib directory. Require an explicit
hardware-decoder log entry and no fallback; then verify visible bars and
clean closure. Successful context creation alone does not establish correct
pixels, real-time rendering, low latency or ten-bit decoder output.

Kernel #114 now passes direct V4L2-request decoding into the Mali-G31
renderer. The optional second patch implements a 4096-sample square-root-grid
BT.2390 lookup for static PQ input and gamma 2.2 output. Enable it with
`--hdr-bt2390-lut=yes` and `--hdr-compute-peak=no`. The default is the
analytic curve. Use a fresh OUT when building. For a bounded timing run use
`benchmark-gpu.py --variant bt2390-lut --decode v4l2request` with the same
arguments and fixture as the reference variant.

Use `compare-gpu-frame.py --player PLAYER --library-dir LIB --out NEW_DIR CLIP`
in the projector desktop session to compare rendered pixels. For the color
fixture, run `make-color-clip.py PATTERNS/pq-colors.nv12 hevc-hdr10-color-reference.mp4`
in the pinned builder. Both tools are in tools/hdr. The generator checks the
decoded 10-bit samples before reporting the encoded digest.
[Projector timing and readbacks](../../docs/hdr-reference.md)
