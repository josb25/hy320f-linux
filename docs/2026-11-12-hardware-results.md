# Hardware results — 2026-11-12

Kernel #94 passed native NV12 pattern and 1080p HEVC decoded-video tests.
Stock HDMI timing/status observations also match the offline register decoder.
Mainline HDMI initialization/capture and measured low latency remain unfinished.

## Debian #94

The operator approved writing `boot_b`, `vendor_boot_b`, `init_boot_b` and the
4 KiB one-shot `misc` record. Image hashes and Android identity passed the
guarded checks. All four writes returned OKAY at 12:02:47–49 Europe/Berlin.
Debian booted with `sunxi_cedrus.contiguous_capture=1`, `h726_afbd.video=1`,
and `video_hold_ms=40`. No live decoder-module replacement was used.

| Check | Result |
|---|---|
| Valid NV12 atomic TEST_ONLY | Accepted |
| Scaling / RGB blending rejection | Passed |
| Bars → white → black → bars | Operator confirmed; desktop restored; utility exit 0 |
| HEVC PRIME descriptor/import | One linear NV12 object, 3,133,440 bytes; pitch 1920; UV offset 2,088,960; import accepted |
| Offscreen HEVC direct preparation | 100 frames, exit 0 |
| Offscreen staged preparation | 100 frames; visible NV12 MD5 `d3e46f0336c0e499f5502d7a46ffebe5`, matching software |
| Staged decoded-video scanout | 100 frames; repeated after first run was missed; moving pattern seen; software restored UI and VT |
| Direct decoded-video scanout | 100 frames; operator confirmed correct moving pattern and desktop restoration |

The synthetic HEVC clip is progressive 1920×1080 at 25 fps, explicit BT.709
limited-range SDR. The staged repeat used 8.679 s wall / 3.354 s CPU; direct
used 5.267 s wall / 0.242 s CPU. This establishes a working decoder-to-plane
path and a large reduction in CPU work. It does not establish full-rate
playback: the 40 ms conservative hold and timer vblank remain, and direct
playback was slower than the clip's intended four seconds. Physical HDMI
latency was not measured. H.264, 4K and HDR were not tested on this new
contiguous allocation path.

Post-test: VT1 restored, video plane inactive, hold still 40 ms. Retained
filtered kernel logs contain no observed display timeout, IOMMU fault or
oops during these tests. Existing zram/staging notices are present. eMMC
enumerated as `mmcblk0` in this boot, remained read-only, and boot-control CRC
was valid: A=(priority 14, tries 1, successful 1), B=(15,0,0). Discover the
partition by PARTNAME; do not hard-code the mmcblk index.

Evidence: [logs/2026-11-12-svp94](logs/2026-11-12-svp94/), including the exact
test manifest, operator-result record, wrapper logs, DRM state and counters.
The original tested `out/svp/` images remain preserved. The system was then
normally rebooted into stock Android for HDMI observations.

## Stock HDMI observations

The source was connected to the projector's HDMI socket, with Android manually
left on HDMI. Two copies of the 42-register whitelist were captured for both
locked input and HDMI unplugged. No receiver/HPD/EDID/CEC writes were sent.
The operator found no Game/Low-latency preset in the picture menu.

| Observation | Locked source | Unplugged |
|---|---|---|
| Presence mask, LINK `0x37a & 15` | `4`, receiver index 2 | `0` |
| LINK[1] bit 5 / PHY[0x9ab] bit 2 | Both set | Both clear |
| Stock application | `kSrcId_HDMI_2`, SignalStable | NoSignal |
| Format | RGB 12:12:12, BT.709, full range, SDR | Last colour metadata can remain stale |
| Active / total geometry | 1920×1080 / 2200×1125 | Timing registers invalid/stale; rejected |
| H front/sync/back | 88 / 44 / 148 | Not interpreted |
| V front/sync/back | 4 / 5 / 36 | Not interpreted |
| DE start H / V | 192 / 41, matches stock app | Not interpreted |

The measured counter gives approximately 222.744 MHz TMDS. With the matching
stock RGB12 metadata, multiplying by 8/12 gives about 148.496 MHz pixel clock
and 59.998 Hz, consistent with stock's 60000 milliHz report. Treating TMDS
directly as pixel clock would be wrong here. The kernel observer intentionally
rejects this deep-colour format; offline inspection does not add 12-bit
capture or scanout support. Its initial 8-bit path still needs a real 8-bit
input test and a verified initialized-receiver owner.

This verifies the presence/status index for the exposed socket. Outbound
HPD/EDID port numbering has not been exercised. Clock-summary gate rates
are not a measurement of physical panel refresh.

The first diagnostic session swallowed a command during startup, so the
collector now primes the shell with blank commands and preserves raw replies
before parsing. Native Windows text output now explicitly uses UTF-8. The
unplugged capture completed end to end; the locked capture's app status was
recovered separately after its original text-encoding error.

Raw replies, full app status, clock summaries and stock binaries remain in
private ignored/external storage. Tracked summaries, source hashes and
collection details are in [logs/2026-11-12-hdmi](logs/2026-11-12-hdmi/).
`tools/hdmi/inspect-stock.py` analyzes saved files without device access.
Real RGB12/unplugged byte fixtures now check that the C decoder fails closed
on unsupported deep colour and refuses invalid no-signal timings.

The captured input-ring register is `0x05000440 = 0x7801` (mode 8,
read offset 7), outside the explicit mode-3/mode-4 ring cases modeled from
the stock accounting function. A zero ring contribution or its calculated
total is not a validated latency measurement for this RGB input.

Validation after implementation: 12 Python checks and sanitized C synthetic/
observed fixtures passed. Offline inspector geometry agrees with independent
stock app status for both locked samples; both unplugged samples are rejected.

## Additional implementation

The previously missing `libhalhdmi.so` and `libhalmcu.so` were read from stock
Android into private analysis storage. `libhalhdmi` UpdateEDID at `0x27c4`
constructs four callback frames of 132 bytes: u32 length 67, LE16 command
`0x0111`, selector `(port << 2) | chunk`, 64 data bytes, then zero padding.
RequestEDID at `0x2dc8` uses length 3 and command `0x0315` plus port.
`libvideo` exposes the MCU ioctl wrapper at `0xc8cc` and registers the HDMI
send handler from `0xccf8`. The separate `libhalmcu` socket format has a
different envelope and must not be substituted for these callback frames.

`protocol.py` now provides offline EDID update/request serializers with exact
layout/reassembly checks. They require the conservative development EDID.
No packets were sent; ACK/retry semantics, HPD ordering, EDID readback and the
ARISC RPM transport remain unimplemented. Output artifacts are under ignored
`out/hdmi/`; presence index 2 is not an authorization to publish them.

Next engineering work: actual receiver/MCU power/clock/PHY sequencing,
Linux-owned VINCAP buffers and direct SVP routing, colour-range conversion,
verified frame-completion retirement instead of the arbitrary hold, then
physical latency measurement and 4K/memory-pressure regression checks.

## Input mode list and the panel

The user reported offered rates 119.88, 59.96, 59.94, 50, 30, 29.97, 25,
24 and 23.98 Hz. The fractional video rates use the nominal rate / 1.001;
Linux describes the corresponding optional reduced-frame-rate timings in its
[DV timings API](https://docs.kernel.org/userspace-api/media/v4l/vidioc-g-dv-timings.html).
The specific origin of 59.96 Hz has not been decoded from the source EDID.
These offered input modes do not prove native panel operation at every rate.
Only 1920×1080 output at about 60 Hz has been verified by this mainline driver.
Scaling, repetition/dropping, possible interpolation and true 120 distinct
displayed frames need separate measurements. No motion-interpolation or
native-120-Hz capability is claimed.
