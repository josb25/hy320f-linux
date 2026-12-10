# Gaming vision for the HY320F

Status: planned, 2026-11-13. User priority: **native rebuilds/decompilations
first**, followed by retro emulation and native PC/engine ports.

The projector should offer a controller-driven Games entry alongside its
media applications and HDMI input. A game opens with its saved controller,
video and audio settings, then returns cleanly to the launcher on exit.
The initial game profile uses SDR and simple scaling; HDR video processing
and additional shader effects are separate options with measured costs.

## First native rebuild candidates

These are validation candidates, with no HY320F playability claim yet.

| Track | Candidate | First engineering gate |
| --- | --- | --- |
| Mario 64 | sm64ex / a maintained SM64 native port | Pin a source revision; ARM64 build; verify an available OpenGL backend and gamepad input |
| Sonic | RSDK native engines and Sonic decompilation projects | Choose title/revision, build engine and matching game code, verify graphics/shader backend and asset loading |
| Zelda, 2D | A Link to the Past native rebuild family | Validate supported assets, ARM64/SDL build, timing, saves and audio |
| Zelda, 3D | Ship of Harkinian / related native ports | Audit the chosen revision's ARM64 dependencies and renderer before promising runtime support |

The confirmed graphics baseline is Mali-G31 MC1/Panfrost with desktop
OpenGL 3.1, observed during the HDR player work. A project requiring another
API or newer GL version needs a demonstrated backend first. ARM64 build
support, renderer support and sustained game performance are separate gates.
Native internal resolution may be lower than the fixed 1920x1080 panel output;
start with the original game's resolution and simple scaling, then test higher
resolutions and optional enhancements independently.

Build inputs include each project's supported user-supplied game data.
Platform packages contain engines, launchers and configuration; game assets
and saves have their own locations and are not added to this source repository.
Keep full third-party sources/builds in ignored work/build storage outside
OneDrive, with pinned source revisions, dependency manifests and artifact hashes.

## Platform work required for a useful game appliance

| Area | Acceptance evidence |
| --- | --- |
| Launch/exit | Start from the controller/remote, exit without a keyboard, restore desktop and input focus |
| Wired gamepads first | Buttons, sticks, dead zones, mapping, hot-plug, reconnect and two-controller operation |
| Bluetooth gamepads | Repeat input and latency checks under wireless/network load; verify reconnect after reboot |
| Audio | Working output, volume control, stable buffering and audio/video sync; current internal-speaker work remains required |
| Frame pacing | Test the game's original target rate and any selected 30/60 FPS mode; record median/p95/p99 frame time and missed frames |
| Input latency | Measure button-to-photon with a wired baseline, then Bluetooth; report the complete display/controller path |
| Memory | Record process RSS, GPU buffers, swap/page faults and OOM behavior during sustained play on the 1 GiB system |
| Thermal stability | Repeat a representative 30-minute session and inspect throttling, temperatures when available and fan behavior |
| Saves | Persistent per-game saves, clean exit and reliable restoration after restart |
| Display | Aspect ratio, integer/nearest scaling where appropriate, fullscreen behavior and verified presentation timing |

A game's native frame budget depends on its selected rate: 16.67 ms at 60 FPS,
33.33 ms at 30 FPS, and 50 ms at 20 FPS. Higher-rate enhancement modes must be
validated separately from the original game timing. Optional CRT shaders,
texture packs, interpolation and similar effects enter only after the baseline
has enough GPU/memory headroom.

The existing experimental video plane's 40 ms hold is not a gaming latency
solution. Native games initially use the RGB/Panfrost path; exclusive KMS or
compositor bypass can be compared once buffer retirement is proven. Low-latency
HDMI is the separate path for external consoles. Both tracks benefit from the
same display timing, controller, sound and thermal work.

## Milestones

1. **Native build feasibility:** select one initial title, pin source and inputs,
   cross-build ARM64 and smoke-test the chosen renderer in a separate directory.
2. **One playable native rebuild:** controller, audio, saves, launcher return,
   original-rate frame pacing and a sustained memory/thermal test all pass.
3. **Native collection:** repeat the same per-game qualification for Mario,
   Sonic and Zelda candidates; publish settings and measured results per title.
4. **Retro emulation:** start with 2D consoles/handhelds and PS1 as test targets;
   evaluate N64/Dreamcast/PSP individually after baseline measurements.
5. **Native PC/engine ports:** add selected Doom/Quake/SDL-style applications
   through the same controller/audio/pacing/packaging checks.

RetroArch run-ahead is optional after baseline latency is measured. It needs
suitable save-state behavior and CPU headroom; extra instances also need a
memory check. It should not be enabled by default on this 1 GiB system.
See the [Libretro run-ahead documentation](https://docs.libretro.com/guides/runahead/).

## Candidate source references

* [sm64ex source and renderer options](https://github.com/sm64pc/sm64ex)
* [RSDKv5 source and Linux build instructions](https://github.com/RSDKModding/RSDKv5-Decompilation)
* [Shipwright / Ship of Harkinian](https://github.com/HarbourMasters/Shipwright)
* [Zelda 3 native rebuild](https://github.com/snesrev/zelda3)
* [Chocolate Doom Linux build documentation](https://www.chocolate-doom.org/wiki/index.php/Building_Chocolate_Doom_on_Linux)

These links identify projects to assess; the selected revisions and exact title
order are still to be established. The current HDMI/HDR driver work continues
alongside this roadmap.
