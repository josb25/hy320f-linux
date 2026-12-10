# HDMI input and keystone in RustTV: plan (2026-11-20)

Goal: HDMI input as a source on RustTV's Home, and a manual four-corner
keystone in Settings → Projector, on the HY320F (H726) under mainline.
Status (2026-11-20): the launcher side of both is built, and so are
`hy320f-hdmi` with its root service and `hy320f-keystone`. The HDMI path
is tested on the device (below). HDMI works through the stock register replay
([hdmi-input.md](hdmi-input.md)). Keystone is applied live by the hardware
KSC since 2026-11-20 ([keystone.md](keystone.md)).

## The H713 project (well0nez/allwinner-h713-linux)

[Repository](https://github.com/well0nez/allwinner-h713-linux), GPL-2.0
code, CC BY-SA 4.0 docs, mainline 6.18, Debian 13. HDMI input, keystone,
autofocus and a launcher work there on H713 projectors (HY310, HY300 Pro,
L018; "HY320" in test is an H713 board, not our H726 HY320F).

**Not portable as code.** On H713 a MIPS co-processor running vendor
`display.bin` owns capture, scaler and panel; the Linux driver
(`sun50i-h713-hdmirx`) only sends it remote calls over `cpu_comm` and reads
its capture ring. The H726 has no such firmware path: its receiver logic is
native ARM (`TV303_Drv` in `lib_dp_hdmirx.so`), which is what our
[receiver setup](hdmi-rx-setup.md) work reimplements. Their keystone is a
GPU warp inside their own Wayland compositor (`h713-warp`, every app is its
client); we run labwc and have a hardware keystone block. Their HY310
picture path ("video plane at zpos 1, RGB overlay at zpos 2") is a different
display engine (`sun50i-h713-afbd` with MIPS window chain).

**Worth taking over (ideas and interfaces, not code):**

- The V4L2 shape of the capture device, so ordinary tools work:
  `ENUM_INPUT` with `V4L2_IN_ST_NO_SIGNAL`, `QUERY_DV_TIMINGS`,
  `V4L2_EVENT_SOURCE_CHANGE`, `S_EDID`/`G_EDID`, `EXPBUF` for DMA-BUF
  import, audio presence/rate as read-only controls. Our planned
  observer ([hdmi-input.md](hdmi-input.md)) already follows this.
- EDID: clear Deep Colour bits when the pipeline can't take 10/12 bit;
  pick the EDID block per port.
- UX: a "No signal on HDMI" page instead of black; Home key over HDMI
  opens the launcher's menu; picture controls as a small fixed set.
- Keystone over overlays: anything drawn over a warped picture (menus,
  "No signal") must be pre-warped with the same geometry, or drawn into
  the warped output. With the hardware KSC after the blender this comes
  for free (see below).
- Their measured cost of a GPU warp on a Mali-G31: about 1.8 ms per 1080p
  frame and 0.6 GB/s. Useful as the fallback's budget.

## Keystone: the hardware KSC, not a GPU warp

The UI plane already runs AFBD → SVP → **KSC** → LVDS
([display-driver.md](display-driver.md); tvdisp top `0xa0` = `0xf` routes
through KSC). Warping there corrects everything at once: labwc, every app,
the launcher's menus and later the HDMI picture. It costs no GPU time; our
Mali-G31 is already the bottleneck for the launcher
(about 20 to 25 fps with Skia).

A GPU warp in labwc would need a wlroots render pass of our own on every
frame (labwc has no output warp). Keep it as a fallback only if the KSC
can't be driven.

What we have:

| Piece | Where | State |
|---|---|---|
| Register map (status, commit, IRQ) | `upstream/h726-customOS/re/ksc.md` | partly decoded: `0x08` commit/IRQ, `0x0C` version, `0x1B` busy; `0x04`..`0x100` written by `ksc_reg_update_all` |
| Kernel module | `work/vendor-ko/sunxi_ksc.ko` (69 KB) | `/dev/ksc` char device: `KSC_SET_PARA`, `KSC_GET_PARA`, `KSC_ONLINE_ENABLE`, LUT memory by mmap/DMA-BUF, three LUT banks |
| The math | `work/android-vendor/lib/libksc.so` (27 KB, ARM32, stripped but exported) | `libksc_set_para`, `init_proj_mat`, `coords_warping`, `ksc_cal_lut`, `ksc_init_lut(_header)`, `ksc_cal_valid_area`, `init_down_scaler_para`, `ksc_init_filter_lut` |
| Live DT | `work/livedt/soc@3000000/ksc@5900000` | reg, IRQ 105, 480 MHz clock, `ksc_mem_phy_addr_str` (the LUT carve-out) |

Steps, in the order that needs no flash first:

1. **Reimplement libksc's math** (four corners → projection matrix → LUT)
   from its disassembly, as a pure, tested C or Rust function, with
   native-code comparisons like the receiver work (`tools/android-re/`).
   *Done for the coordinate grid* (2026-11-20, [keystone.md](keystone.md),
   `tools/ksc/`): region and stride match libksc in all 191 checked corner
   sets, entries are 93 to 96 % bit-exact and never more than 1/16 px off.
   The filter table after the grid and zoom are still open.
2. **Record ground truth on Android** (dual boot, read-only, Android off the
   network): set known corners in the stock keystone menu, then read
   `0x05900000`..`0x05900100` and the LUT carve-out through the dp telnet
   shell. Compare with step 1. This needs the projector on and the user to
   set the corners on the stock menu. *Not needed*: the vendor code run
   offline reproduces the live registers ([keystone.md](keystone.md)).
3. **Decompile `ksc_reg_update_all` / `ksc_reg_pq_setting`** for the bitfields
   of `0x04`..`0x100`; check against the step 2 dump. *Done* by emulating
   `ksc_reg_update_all` (`tools/ksc/ksc-ko-regs.py`).
4. **Mainline driver**: a small platform driver (or part of `h726-afbd`)
   that owns the LUT carve-out, writes the registers, commits on `0x08`
   bit 20 in vblank, and takes the four corners from userspace. Interface:
   a sysfs or ioctl `corners = x0 y0 x1 y1 x2 y2 x3 y3` in panel pixels; the
   LUT is computed in the kernel or by the tool (step 1 code). *Not
   needed for now*: the tool programs the block through `/dev/mem`.
5. **Device tool** `hy320f-keystone get|set|reset|apply`
   (`tools/ksc/hy320f-keystone.c`, built 2026-11-20). It keeps the corners
   in `/var/lib/hy320f/keystone/corners`, a directory the launcher's user
   owns. It refuses corners outside their quarter or not convex. Since
   2026-11-20 the root service `hy320f-keystone watch` applies them to the
   KSC at boot and on every change; tested live from the launcher.

## RustTV side

The launcher already has device files (`/etc/rusttv/device.d/*.toml`,
`linux/device_file.rs`; the Projector tab with Focus). Both features extend
them, so the launcher stays device-neutral and the HY320F's image supplies
the commands.

### Keystone: a "corners" control

```toml
[[tab.control]]
id = "keystone"
label = "Keystone"
labels = { de = "Trapezkorrektur" }
kind = "corners"
size = [1920, 1080]
get = ["hy320f-keystone", "get"]          # prints 8 numbers
set = ["hy320f-keystone", "set"]          # gets 8 numbers added
```

Built 2026-11-20 (launcher `corners.rs`, `ui/corners_view.rs`, quick.slint
`CornersView`). OK on the row opens a full-screen grid with the four
corners marked at the screen's corners:

- The arrows move the marked corner, faster while held (2 px, up to
  24 px a step).
- OK goes to the next corner clockwise, after the last to Done; Reset is
  beside Done.
- Back is Done.
- The pointer marks the corner of the quarter it is over and drags it.
- A corner stays in its own quarter, and a move that would fold the
  picture doesn't happen.
- Every move goes to `set` at once, one at a time (the latest waits while
  one runs).
- Each corner shows its offset ("+40, +20"); a refusal of the tool shows
  in the middle.

Opinionated: one acceleration, no per-axis modes. The launcher only sends
corners; it never computes the warp. Once the KSC applies them, the grid
itself shows the result.

### HDMI input: an entry in the top-right menu (built 2026-11-20)

```toml
[[input]]
id = "hdmi"
label = "HDMI"
app = "hy320f-hdmi.desktop"          # Exec=hy320f-hdmi show, NoDisplay=true
watch = ["hy320f-hdmi", "watch"]     # a line per change: "signal 1920x1080@60" | "no-signal" | "absent"
```

- No Home tile: the launcher (branch `hy320f` in
  `C:\Tech\rusttv`; first written on `hdmi-input`) shows the input
  as `QuickAction::Input` in the top-right menu, next to Network, named by
  the device file. Opening it launches the desktop entry like any app, so
  Home, the side menu and the app overlay work over it.
- **Switches automatically** (decided 2026-11-20, no setting): the launcher
  runs `watch` for as long as it runs; a line that newly says `signal`
  brings the input to the front, over Home or any app. A picture that is
  already there when the launcher starts doesn't switch.
- When the signal goes, `show` shows "No signal" for 5 s and ends, back to
  where the launcher was. Opened by hand without a picture, it shows
  "No signal" (or "not available" without the service) until Back.
- The picture doesn't go through a client buffer. The root service
  `hy320f-hdmi.service` (`tools/hdmi/hdmid.py`) brings the receiver up at
  boot, as `up.sh` did, and polls the lock every 0.1 s. It writes
  `/run/hy320f-hdmi/status`, which `hy320f-hdmi status|watch` read.
- `hy320f-hdmi show` is the viewer. It writes its PID to
  `/run/hy320f-hdmi/show` and shows one black mpv frame with the
  "No signal" text, kept still (`--keep-open`).
- While the viewer runs and a 1920x1080 signal is stable, the service
  starts the capture, routes it to the panel the first time
  (`watch.py route`) and turns the desktop's AFBD layer off. Every page
  flip turns that layer back on; the service turns it off again within
  0.1 s, which is why the viewer's page must not redraw.
- Without the viewer or the signal, the capture stops (black) and the
  desktop's layer is on again. No registers are restored: the route stays
  under the desktop.
- At bring-up the service publishes our 1080p 8-bit EDID
  (`protocol.edid_1080p`) with HPD low, then sets HPD high. The MCU
  otherwise serves the stock EDID, and a PC then sent 3840x2160@30, which
  the capture can't take. A PC that read the stock EDID earlier needs a
  cable replug to read ours; a software HPD pulse wasn't enough.
- `status` says "absent" until the service's first stable reading. The
  launcher treats "absent" as unknown, so a picture already there at boot
  or after a service restart doesn't switch to HDMI; one that arrives after
  "no-signal" does.
- The receiver snapshots the replay needs are private. The image copies
  them from `work/hdmi-ref` to `/var/lib/hy320f/hdmi-ref` when present;
  without them the service doesn't start and the input is `absent`.
- Detection limits: a cable change sets no receiver status bit (stock
  captures), so only a picture arriving (lock and timings) can switch;
  5 V/hot-plug through the HDMI MCU and CEC "active source" are unchecked.
- The replay path is already the low-latency one (capture → SVP → panel,
  no GPU or compositor). A driver would replace the replay and the
  layer-off workaround (the DRM driver could keep the UI layer off while
  HDMI shows).

### Service on hardware (2026-11-20, kernel #120)

A PC on the HDMI socket, 1080p60 8-bit after our EDID and a replug. A page
flip shows as a change of AFBD 0x178; a script sampled it and the UI
layer bit (0x140 bit 0) every 4 ms.

- Bring-up from a fresh boot: no hang; `no-signal`, then
  `signal 1920x1080@60`; 4K showed as `unsupported 3840x2160` with the
  viewer's "only 1920×1080" page and no route.
- Viewer open: routed on the first stable signal, UI layer off in every
  sample, no flips in 4–10 s (labwc stays still under a kept mpv frame).
  The capture held the PC's desktop.
- Leaving (Back): capture stopped, UI layer on, the launcher drew and
  flipped normally (117 flips for two key presses). No register restore,
  no hang.
- Re-entering: capture restarted, no second route.
- Opened from the top-right menu and switched to by itself when the
  service reported a new signal.
- Found and fixed: the launcher froze (SIGSTOP) the viewer after its
  window had closed but before mpv exited, because Home came to the front
  first. The viewer stayed stopped, and the service kept the picture over
  Home. The launcher now freezes only apps with a window open and
  continues a frozen app whose last window closes (`linux/tasks.rs`). The
  service also ignores a stopped viewer and turns the UI layer on when it
  starts.

## Order of work

1. Keystone math from libksc (offline), plus the launcher's corners
   control against a stub tool. Both need no hardware.
2. Android ground-truth dump (projector on, user sets corners on stock).
3. KSC driver and `hy320f-keystone`, one flash.
4. HDMI: test the service on the device (entering, leaving, a source
   plugged in later), then put it in an image.
