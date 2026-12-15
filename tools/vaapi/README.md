# HY320F VA-API V4L2-Request Driver

Stateless V4L2-Request VA-API backend (`v4l2_request_drv_video.so`) for the
Allwinner H726 Cedrus VPU on mainline Linux 6.18+, providing hardware decode
(H.264, HEVC, VP8, MPEG-2) and zero-copy `DRM_PRIME_2` DMA-BUF export for native
and Flatpak applications (including GNOME Connections `org.gnome.Connections.Devel`,
FFmpeg, GStreamer, and Chromium/GTK 4 consumers).

## Upstream Source

Vendored from [`masterxq/libva-v4l2_request`](https://github.com/masterxq/libva-v4l2_request)
(`lisbon` branch, commit `6ae582d44e67ad383f126b2977a1d0ef8243222f`), which is
Ondrej Jirman's (`megi`) Linux 6.x stateless V4L2-Request VA-API rewrite (zero
`libudev` dependency).

Local HY320F adaptations in `libva-v4l2-request/`:
- `src/meson.build`: header-only `libva`/`libdrm` dependencies with `-Wl,--as-needed`
  so `v4l2_request_drv_video.so` links only `libc` / `libpthread` and can be
  `dlopen()`'d cleanly by any Flatpak runtime's `libva.so.2`.
- `src/driver.c`: fallback `/dev/video0..63` `stat()` scan when `/sys/dev/char`
  is unavailable inside a sandbox.
