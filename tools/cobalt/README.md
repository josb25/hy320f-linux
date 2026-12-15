# Cobalt 25 (YouTube TV) for HY320F

Native Wayland Starboard port of Cobalt `25.lts.60` with VA-API
(`libva-v4l2-request` on Allwinner Cedrus) hardware H.264/H.265 decode via
stock Debian FFmpeg.

- `arm64x11_egl/` — the Starboard platform directory. Copy it to
  `starboard/linux/arm64x11_egl/` in a Cobalt `25.lts.60` checkout. Despite the
  name it has no X11 dependency: `application_wayland.cc` talks to labwc via
  `wayland-egl` + `xdg-shell` + `wp_viewporter` (renders 1920x1080 as set by `hy320f-youtube`, scaled to the
  output by the compositor). The `*-client-protocol.{c,h}` files are generated
  with `wayland-scanner` from `wayland-protocols` (stable `xdg-shell` and
  `viewporter`).
- `cobalt-25.lts.60-hy320f.patch` — changes to upstream files (apply with
  `git apply` in the Cobalt checkout): platform registration, Cedrus decoder
  selection, codec caps (H.264/H.265 only, up to 1080p60), EGL display on the Wayland connection and
  swap interval 1, `--no-as-needed` linking, aarch64 build fixes.
- `hy320f-youtube` — launcher installed to `/usr/local/bin`; expects the binary at
  `/opt/cobalt-25/loader_app` and stock Debian FFmpeg + `libva-v4l2-request`.

Build and stage (in the `hy320f-build` WSL distro, tree at `/root/cobalt-work/src`):

```sh
tools/cobalt/stage.sh
```

This syncs `arm64x11_egl/` into the tree, applies the patch if needed, builds
`loader_app` and the fonts, and assembles `/root/cobalt-work/stage/cobalt-25`
(with the extracted Evergreen `.crx`). `tools/mkrootfs.sh` copies that tree to
`/opt/cobalt-25` (`COBALT_DIR`) and installs `hy320f-youtube`;
`rusttv-webapp run youtube-tv` then starts Cobalt instead of WebKit.
