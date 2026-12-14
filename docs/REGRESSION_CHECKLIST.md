# HY320F Hardware & Media Regression Checklist

Check every item matching the subsystems touched by a change after running `./tools/deploy-to-device.sh` and `./tools/smoke-test.sh`.

## 1. Launcher & Settings (`rusttv`, `config/rusttv/*`, `config/labwc/*`)

- [ ] `rusttv-launcher-linux --version` reports `hy320f@<sha>` (no `-dirty`) matching `rusttv.rev`.
- [ ] **Settings tabs present:** General, Sound, Network (including Screen Mirroring / AirPlay + Tailscale), Devices (Bluetooth), **Projector** (Focus, Keystone, Auto Keystone, Projection surface, Mirror, Flip, Rotation, Display / Render resolution), Power & Input, History, RustTV Remote, About.
- [ ] **Projector focus & remote buttons:** Pressing Focus keys on the IR/BLE remote moves the lens motor and shows the test pattern; Settings → Projector → Focus steps left/right.
- [ ] **720p render resolution & animations:** Render resolution shows `1280 × 720` (unless intentionally changed) and Home/Settings animations run smoothly without frame stalls.
- [ ] **No Settings overflow:** Scrolling down to the bottom of any tab (including expanded Wi-Fi, Devices, Projector) keeps the focused row visible and unclipped inside the panel.
- [ ] **Coded Home theme icons:** Monochrome icons on coded themes (e.g. Horizon Frame Pro) preserve recognizable glyph detail and contrast.

## 2. Media & Apps (`tools/cobalt/*`, `tools/ffmpeg/*`, `tools/webapp/*`, ATL/Flatpak)

- [ ] **YouTube (Cobalt 25):** Video starts within a few seconds and plays smoothly for ≥ 15 s with audio and video in sync (no stall/hang).
- [ ] **ARD Mediathek (ATL):** Search/input field opens the on-screen keyboard and D-pad arrows + OK navigate and type characters properly.
- [ ] **ARTE (ATL):** Selecting a video starts playback reliably with audio and video.
- [ ] **Home screen stays hidden:** Switching to a video player or launching playback inside an app does not flash or raise the RustTV Home screen over the player.
- [ ] **Airmouse in APKs:** Pointer movement and clicks work inside Android TV apps running under ATL/ApkStarter.

## 3. Connectivity, Audio & System (`config/NetworkManager/*`, `config/bluetooth/*`, `tools/hy320f-audio-route`)

- [ ] **Audio sink:** When `H726MSP` is present, PipeWire default speaker sink is `Speaker` (`alsa_output.platform-6400000.audio-dsp.*`), never the disconnected `platform-2030000.codec` sink.
- [ ] **Wi-Fi stability:** `wlan0` stays connected across idle + streaming; power-save is `off`; if disconnected, NetworkManager reconnects automatically.
- [ ] **Bluetooth auto-reconnect:** After rebooting with paired devices powered on (speaker, BLE remote, Xbox controller), they reconnect without manual pairing or Settings intervention.
