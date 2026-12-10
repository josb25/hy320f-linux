# TV system backlog (labwc + RustTV launcher)

Collected 2026-11-16 from the user's lists. This complements [roadmap.md](roadmap.md),
which tracks the hardware and kernel side. Status: **done**, **doing**, **open**,
**blocked** (needs a hardware/kernel item first), **ask** (needs a decision by
the user, see the end).

Where each item belongs:
- **RustTV**: the generic launcher, upstreamable (`C:\Tech\rusttv`, branch `hy320f`, on upstream 0.4.0).
- **RustTV-linux**: the Linux platform part of that repo (`src/linux*`, `src/bin/linux.rs`).
- **HY320F**: this repo (kernel, drivers, device tools, image build `mkrootfs.sh`).
- **runtime**: installed on the device afterwards (apt/Flatpak/ssh), not built in.

## Home screen and input

| Item | Where | Status | Notes |
|---|---|---|---|
| Moving tiles works like other TV OSes (arrows swap, no accidental folders) | RustTV | done | Arrows only reorder; resting on a tile only makes a folder for phone drags |
| Remove folders entirely | RustTV | won't do | Decided: keep folders |
| Mouse/air mouse: hover focuses, click opens, right click = menu, wheel scrolls | RustTV | done (needs a check with the air mouse) | Also clicks in the top-right menu, quick panels and power menu |
| Scroll wheel, full keyboard support on Home | RustTV | partly done | Wheel moves a row per notch; keyboard arrows/Enter/Esc worked already; typing to search is open |
| Hide cursor after inactivity and when the D-pad is used | RustTV / labwc | done in the launcher | The launcher hides its cursor after 4 s or on a key; in other apps labwc has no auto-hide (compositor patch or a tool) |
| Focused tile more visible | RustTV | done (ring) | White ring around the focused tile; reflowing bigger tiles not done (a relayout per move) |
| Remove "basic" key hints (Up/Down select, OK opens, Back returns) | RustTV | done | Keep only hints that say something non-obvious; don't add new ones |
| Hero banners more interesting | RustTV | open | Needs content (artwork, backdrops); see Kodi/Jellyfin content below |
| Automatic and custom app categories (rows) | RustTV | open | Desktop entries carry `Categories=`; custom rows need an order-file format change |
| Search in the top-right bar | RustTV | open | Apps first; content search later |
| Add a web app (URL as a tile) | RustTV-linux | open | Desktop entry that opens a kiosk browser window |
| Power button opens the power menu | RustTV + labwc | done (remote key unverified) | `--power`; labwc binds XF86PowerOff; logind ignores the key |
| Full-screen power menu like Android | RustTV | done | |
| Remap unused remote buttons (mic) | HY320F/runtime | open | keyd or the irkeys daemon config; low priority |
| Onboarding: remote mapping, network setup | RustTV | open | Low priority |

## Top bar, Settings

| Item | Where | Status | Notes |
|---|---|---|---|
| Settings icon is a gear | RustTV | done | |
| No Settings tile among the apps | RustTV | done | Settings is in the top bar on every platform; a saved Settings tile is dropped |
| Network button opens Network settings, not a panel | RustTV | done | |
| Network status icons per interface (Wi-Fi strength, LAN) | RustTV + RustTV-linux | done | nmcli, every 5 s |
| Wi-Fi: "Not authorized to perform this operation" | HY320F | done | polkitd was missing; `config/50-hy320f-tv.rules`, installed by `mkrootfs.sh` (`VARIANT=rusttv`) |
| Wi-Fi as a proper sub-page: scan, list, connect with password | RustTV | done | On-screen keyboard (`text_prompt.rs`); a real password connect is still untested. Next: forget a network |
| Bluetooth moves to a Devices page (like Android) | RustTV-linux | done | Search, pair + trust + connect, connect/disconnect; pairing with a real device untested |
| Settings open without the section list jumping | RustTV | done | The list shows once the device tabs are read |
| Original About page reachable from About (RustTV entry) | RustTV | done | |
| "Verlauf" (history) becomes part of Updates | RustTV | open | |
| Customization tab: effects and animations toggles | RustTV | open | Effects is its own section for now (done); merging it with Animations into one tab is still open |
| Fix the Animations menu and its odd procedure | RustTV | open | Folded into the customization tab |
| Show not-yet-implemented features as "coming" (auto update etc.) | RustTV | open | |
| Render resolution setting and FPS counter | RustTV | FPS done; resolution won't do | `RUSTTV_FPS=1` shows frames per second. Rendering at 720p was measured before and did not help on the Mali-G31 (the cost is Skia's shading, not pixels) |
| Background apps: see running apps, close them, set how many may stay | RustTV-linux | open | `linux.toml` `max_apps` exists; needs a page |
| Light resource monitor | runtime | open | Probably a small native app (or part of the background apps page) |

## Device features

| Item | Where | Status | Notes |
|---|---|---|---|
| Volume keys on the remote | HY320F (labwc config) | done | labwc's default binds called `amixer` (not installed); now `rusttv-launcher-linux --volume` |
| Sound actually works (speaker, HDMI out) | HY320F | blocked | Internal codec has no driver yet (roadmap §4). The projector has no HDMI out; "HDMI audio" = HDMI-in audio, blocked on HDMI-in |
| HDMI input: auto-detect, switch, menu entry | HY320F + RustTV | blocked | Receiver not working yet (roadmap §3). Launcher entry can come once a capture device exists |
| Brightness: real (LED) and fallback (gamma) | HY320F + RustTV-linux | open | LED driver unknown (roadmap §3). Fallback via wlr-gamma-control is possible now |
| Focus and keystone | HY320F | blocked | Focus motor and KSC block not driven yet (roadmap §3) |
| Reliably start a dual-booted Android | HY320F | open | Boot menu / misc one-shot (see slot-B test loop) |
| Render quality on fast hardware not reduced for slow hardware | RustTV | done | Settings → Effects (Full/Reduced): reduced turns shadows and the backdrop off (about 42 → 48 fps while scrolling; the backdrop is most of it). Default full; `mkrootfs.sh` presets reduced (`EFFECTS=full` to keep them) with the `effects-reduced` flag file |

## Reported while testing (2026-11-16)

| Item | Where | Status | Notes |
|---|---|---|---|
| On-screen keyboard stops reacting after a long press (Wi-Fi password) | RustTV | replaced | The launcher's own keyboard is gone: its prompts are text fields, and the system keyboard (RustTV's input method, as for apps) types into them |
| System-wide on-screen keyboard for apps (Falkon) | runtime + RustTV | idea | Opens by itself on a text field, by a key combination, or from a side menu (long-press Home, like the Steam Deck). wvkbd 0.15 is in Debian; labwc 0.20 has virtual-keyboard and input-method protocols |
| KDE Connect connects, but the phone can't control the projector | RustTV-linux + runtime | in progress | labwc has no RemoteDesktop portal: `rusttv-portal` is one (xdg-desktop-portal backend, libei server via reis, input through wlr virtual pointer and virtual keyboards). Every session is allowed. Fixed after the first test: reis refused KDE Connect's unnamed libei client (patched, third_party/), and a keymap loop with labwc broke the portal's connection. Needs a test on the device |
| Focused tile shows its name twice (inside and below) | RustTV | fixed | Icon-only and no-artwork tiles already show the name; the name below is only for banner tiles |
| VLC does not start | — | fixed | Only after a launcher restart over SSH (no DISPLAY for Xwayland); the labwc session passes it |
| Dolphin and KDE Connect tiles without icons | RustTV-linux | done | SVG icons (resvg) |

## Reported while testing (2026-11-17)

| Item | Where | Status | Notes |
|---|---|---|---|
| Phone keyboard (KDE Connect) types nothing in Dolphin | RustTV-linux | fixed | Keys reached the portal; the on-screen keyboard's grab swallowed every key but its own navigation. Typing keys now close it and pass on to the app (launcher `60f0f87`). Needs a check with the phone |
| KDE Connect phone mouse | RustTV-linux | works | After KDE Connect was restarted on the device; earlier it had stopped sending after the portal restart |
| Wi-Fi does not connect to the home mesh (WPA2/WPA3, 802.11r) | HY320F | fixed | Association rejected (status 53/54): wpa_supplicant chose FT-PSK/SAE and PMF, which the AIC8800 firmware's connect can't do. Driver now lists its AKMs (`kernel/patches/aic8800-akm-suites.patch`), NetworkManager defaults to PMF off on wlan0 (`mkrootfs.sh`). Live on the device by module reload; in the image from the next build |
| Scale each app's UI separately (Dolphin is tiny), set from the long-press-Home menu | RustTV-linux + labwc | done (not tried on the device) | Tile menu → Size (75–200 %), per desktop id in `~/.local/state/rusttv/app-sizes.toml`; Qt gets `QT_SCALE_FACTOR`, GTK `GDK_DPI_SCALE` (text only), others nothing. A running app restarts at the new size. Holding Home (remote: irkeys sends XF86Launch1 after 0.6 s; controller: Guide held; keyboard: Super+Escape) opens that menu for the app in front; Back returns to it. Launcher `b5bfc1e` (not pushed: the branch is the open PR) |
| Home from a keyboard | labwc | done (not tried on the device) | Super alone = Home (`onRelease`), Super+Escape = app menu. A plain mouse still has no way home from inside an app |
| Cursor stays hidden while hovering tiles | RustTV | fixed | Launcher `a752a64` |
| Game controller drives the UI | RustTV-linux | done for the launcher | `linux/gamepad.rs`: D-pad/hat/left stick = arrows, A = OK, B/Select = Back, Guide = Home, through a virtual keyboard; Home screen, its prompts and the on-screen keyboard. Tested with a uinput pad; a real pad and the "app in front" gate are untested. Launcher `156cc1c`: Y/X = tile menu (the Menu key), Guide held = app menu, and in apps the launcher started that read no controller themselves (not games, Kodi, RetroArch, Steam) the pad sends arrows/Enter/Escape too. Untested on the device |
| Trackpad gestures, keyboard audit of every screen | RustTV | partly done | Keyboard: Menu key = tile menu, Super = Home, Super+Escape = app menu. Still open: a way home with only a plain mouse inside an app, the remote's own menu key, two-finger swipe gestures | Part of the all-inputs rule (launcher CLAUDE.md "UI input") |

## Apps (runtime)

| Item | Status | Notes |
|---|---|---|
| VLC, KDE Connect, file manager, terminal, remote-friendly browser, Jellyfin | partly done | VLC, KDE Connect, Dolphin, Falkon, Flatpak installed with apt; Jellyfin Media Player still open |
| App store usable with the remote | open | Asked again 2026-11-17. No remote-first Flathub client exists; options in the evaluations |
| YouTube client | open | Evaluations |
| Fix Kodi Jellyfin playback (stays on "loading, please wait") | done (software, trade-off open) | The film was HEVC **10-bit**. Cedrus decodes 8-bit H.264/HEVC through `/opt/hy320f-ffmpeg` (ve.md), but outputs no 10-bit format, and Kodi 21's PRIME decoder then loops on "no supported pixel formats" instead of falling back. Now `videoplayer.useprimedecoder` is off: everything decodes in software (10-bit 1080p at ~1x real time on ~3 cores, borderline; 8-bit loses the hardware path) |
| 10-bit HEVC without losing 8-bit hardware decode | done 2026-11-20 | Cedrus (kernel 6.18) now decodes Main 10 to 8-bit NV12 and Kodi's PRIME decoder takes it: `videoplayer.useprimedecoder` is on again (docs/ve.md). Was: | Options: patch Kodi's DRM PRIME decoder to fall back to software when `get_format` offers no hardware format, or 10-bit output from Cedrus (P010 in the kernel and the video plane) |
| Remove the aftermarket Kodi skin | done | Estuary again; Arctic Horizon 2 moved to /root/removed-kodi-skin |
| Game controllers, games, retro emulation | open | See [gaming.md](gaming.md) |
| Home Assistant / MQTT, Music Assistant client and player | open | |
| Kodi library as a source for home-screen content | open | Evaluations |
| Local web page for control and setup (terminal, screen, settings) | postponed | Evaluations |
| Screen mirroring: AirPlay (iPhone, Mac) and the Android equivalent (Miracast / Google Cast) | open | Requested 2026-11-16. To evaluate: UxPlay (AirPlay mirroring, GStreamer; in Debian) needs H.264 decode at 1080p, so the Cedrus hardware path matters; Miracast needs Wi-Fi Direct from the chip's driver; Google Cast receivers are not openly licensed |

## Evaluations and recommendations

- **Theming with third-party skins:** recommendation: no. A skin API freezes the UI's internals, every skin has to be tested on slow hardware, and it works against the goal of performance and reliability. Instead: a small set of built-in options (accent colour, effects on/off, density) in the customization tab.
- **RustTV Remote vs. a standard protocol:** the phone remote works with KDE Connect today (media keys, touchpad, keyboard). Recommendation: keep RustTV Remote as is (no further work) and point users to KDE Connect.
- **Local control web page:** recommendation: Cockpit (packaged in Debian, has a terminal, services, logs, networking, updates) instead of building one. Remote screen control needs a VNC/WebRTC add-on (e.g. wayvnc + noVNC).
- **App store:** GNOME Software and KDE Discover need a mouse. Options: a remote-first front end over Flatpak (a RustTV page listing curated Flathub apps), or Discover with the air mouse. Recommendation: a curated page in RustTV-linux later; until then Discover.
- **YouTube:** candidates: SmartTube (Android only), the Kodi YouTube add-on (needs an API key), Grayjay (desktop, mouse UI), a TV web client in a kiosk browser (youtube.com/tv blocks unknown browsers). Needs a test on the device.
- **Kodi library as a content source:** Kodi has a JSON-RPC API (recently added, in progress, artwork). RustTV could show a "Continue watching" row from it. Feasible; it's a RustTV-linux content provider.
- **Optimizations optional:** done as settings with per-device defaults, not compile-time flags, so one build serves all.

## Decisions (2026-11-16)

1. **Folders:** keep them as they are.
2. **Licensing:** ask the upstream author first (Slint's royalty-free licence excludes embedded devices, so the projector build needs GPLv3 or a Slint licence).
3. **Placement:** generic TV-box features in RustTV, Linux-specific ones in its Linux part, projector hardware/kernel/config in hy320f-mainline, apps installed at runtime (in the image only when essential).
4. **Commit:** the mouse/power/network batch is committed locally on `linux-platform`.
5. **Local web control page:** postponed.
6. **Phone remote:** keep RustTV Remote as is; KDE Connect as an app; add general multimedia control over the network (e.g. MPRIS over the network or a DLNA/UPnP renderer, to evaluate).
7. **Theming:** built-in options only, no third-party skins.
8. **Effects level:** a Settings option for now; an image must be able to preset it before first boot (a config file in the rootfs).
9. **YouTube:** no preference; try the candidates.
10. **Order of work:** Kodi Jellyfin playback, Wi-Fi settings page (+ Bluetooth to a Devices tab), image setup in mkrootfs.sh, performance (pre-blurred shadows, render resolution, FPS counter). Done 2026-11-16, except pre-blurred shadows and render resolution: measured, they would not help (shadows cost ~0 fps, 720p did not help).

## Memory (2026-11-22)

- **Console framebuffer:** the kernel's fbdev emulation keeps an 8 MB console framebuffer in CMA. It is never shown once labwc runs, and unbinding fbcon does not free it. On the next boot image, try `drm_client_lib.active=` (empty) or `drm_kms_helper.fbdev_emulation=0` on the command line. The cost is losing boot messages on screen; the serial console stays.
- **Launcher GPU memory:** about 25 MB of the launcher's 65 MB of GPU memory is Skia's 4x MSAA depth/stencil plus a full-screen depth buffer. Check whether Slint/Skia can run without them.
