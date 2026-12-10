# Audio: the built-in speaker (2026-11-20)

## Hardware path

Stock DT `codec@2030000` (`allwinner,sunxi-snd-codec`) with `codec_plat`
(DAC FIFO `0x02030020`, DMA request 7) and `codec_mach` (routing SPK ←
LINEOUTL/R). The speaker amplifier is enabled by **PL2 high** (vendor
`pa-pin-0`, 30 ms settle). Android sets `dac-src = "I2S"` and `tx-hub-en`:
its DAC is fed by the TV audio hub (`vs,trid-audio-bridge`), not the FIFO,
which is why the Android clock dump during video playback shows the DAC
clock off. The codec's own FIFO path still works and is what Linux uses.

Register layout: the A523 (sun55iw3) codec, Allwinner BSP
`snd_sun55iw3_codec.h` (Radxa `allwinner-bsp`). No output mixer: each DAC
feeds its line output. `0x310` DACL_EN 15, DACR_EN 14, LINEOUTL_EN 13,
L unmute 12, LINEOUTR_EN 11, R unmute 10, LINEOUT_GAIN: [2:0] on the H726
(stock mask 0x7; not the A523 [4:0] table). `0x348` ALDO_EN 31, VRP_LDO_EN 24.
`0x314` is a chopper register here, not the H616 mixer (writes read back 0).

Clocks (`work/brandy/clock_autogen.h`):

| Register | Use |
|---|---|
| `0x078` PLL_AUDIO | EN31 LDO30 LOCK_EN29 LOCK28 GATE27 SDM24 P[21:16] N[15:8]; pattern `0x178`. U-Boot: N=128 P=5 (614.4 MHz), LDO on, off |
| `0xa60` | DAC clock: gate 31, mux 24 (0 = PLL_AUDIO), M[4:0] |
| `0xa6c` | codec bus gate 0, reset 16 (U-Boot leaves both on) |
| `0x70c`, `0x804` bit 0 | DMA bus gate/reset, DMA MBUS gate |

## Checks on hardware (kernel #120, devmem only)

1. PLL_AUDIO `0xE8047F00` → `0xF8047F00` (locked), DAC clock `0x80000018`
   (614.4 / 25 = 24.576 MHz).
2. DAC_DPC enable, FIFO flush: FIFO status shows underrun, i.e. the DAC
   pulls samples. 100 words written to `+0x20` drained within 10 ms and
   DAC_CNT read 100.
3. `0x348` = `0x81010000`, `0x310` = `0x0300FC1A`: no hang, no sound (amp
   off). The earlier `codec_tone.py` hang was not reproduced.
4. Audible test: `spk-test.sh [s] [gain]` (codec sine pattern, PL2 high for
   a few seconds, then off). Pending: needs someone listening.

## Linux driver

- CCU (`ccu-sun50i-h726.c`): `pll-audio-4x` modelled like the A523
  PLL_AUDIO0 (SDM table, 4 × 22.5792 / 4 × 24.576 MHz exact, so 44.1 and
  48 kHz content both play at the right pitch), `audio-codec-dac`,
  `bus-audio-codec` + reset, `mbus-dma`. Probe sets PLL_AUDIO EN/LDO/LOCK_EN.
- DT: sun6i DMA (`sun50i-a100-dma` config), R_PIO with the A523 R pinctrl
  driver (no `vcc-pl-supply`, so the PL bias stays as U-Boot set it), codec
  with `allwinner,pa-gpios = PL2`, routing Speaker ← LINEOUT.
- `patches/linux-sun4i-codec-h726.patch`: `allwinner,sun50i-h726-codec` in
  mainline `sun4i-codec` — H616 FIFO/DMA quirks, H726 analog widgets, LDO
  power-up at probe, output stage at 0x340 (see below). Module, loaded
  by udev.

### 2026-11-20: loading the codec cut the SD root (fixed in the DT)

On #125, `modprobe sun4i-codec` killed the Debian root twice. The live log
showed `usb 4-1: USB disconnect` 2 ms after the codec requested PL2. PL data
went `0xc8` → `0xc0`: PL3, the USB socket's 5 V, was cleared. Cause: since 6.18
`pinctrl-sunxi` writes a per-bank shadow of the data register (seeded at
probe), and the initramfs had set PL3 with `devmem` after the probe. Fix:
DT regulator `usb0-vbus` (fixed, PL3, always on), so the kernel owns the pin.
The initramfs `devmem` is now only a warned fallback. Checked on #127
(2026-11-20): `gpio-3 regulator-usb0-vbus out hi`, `gpio-2 allwinner,pa`.
After `modprobe sun4i-codec`, PL data was `0xcc` (PL3 still set), with no USB
disconnect or I/O error. PipeWire shows "Internes Audio Stereo" as the default
sink, and pw-play ran. The temporary blacklist
(`hy320f-audio-hold.conf`) is removed. Rule: never set a pin behind the GPIO
driver on a bank Linux also drives.

### 2026-11-21: the speaker was only getting a leak (output stage at 0x340)

Kodi was very quiet even at line out raw 31. Ear tests with a 440 Hz tone:
line out gain 31, 7 and 2 sounded the same, and clearing the line out
enable/unmute bits during playback changed nothing. Setting `0x340` bits 31
and 21 during playback made it much louder at once. So the A523 layout was
wrong for this part of the codec; before, only a leak reached the amplifier.
Phase test: same on both channels and left only were heard, opposite phase
cancelled, so the amplifier sums L and R normally.

Source: the stock H726 driver (`bsp/drivers/sound/platform/snd_sun50iw15_codec.c`,
`snd_soc_sunxi_internal_codec.ko` in the stock `vendor_dlkm`, 32-bit ARM),
disassembled:

- `sunxi_set_dac_out_sel` (enum DAC_OUT_NULL/SPK/HPOUT/HPOUT_SPK): for the
  speaker it sets `0x310` bits 12/10/13/11, then `0x340` bit 31, then bit 21,
  then enables the PA pin. Off is the reverse order.
- Probe: `0x310` [2:0] = `lineout-gain` (mask 0x7, so the stock 7 is the
  maximum) and `0x310` [30:28] = `hpout-gain` (7). Same probe also writes
  DAC DAP/DRC/HPF and the jack registers (not ported).
- `0x324` and `0x314` ignore writes on this chip.

Driver (#127 modules, `sun4i-codec.ko` md5 `9df4efab…`): DAPM `Output Stage`
(0x340 bit 31, event sets bit 21) between the line outputs and `LINEOUT`;
line out gain is a 3-bit control at 7, [30:28] at 7. Ear test of [30:28] 0
vs 7: no audible difference. Checked after reboot: `0x310` = `0x7000fc07`,
`0x340` = `0x86204000` while PipeWire holds the device, no USB/SD errors.
Kodi through the speaker: loud enough (user, 2026-11-21).

### 2026-11-21: HDMI-in audio, the stock path (not ported)

Stock `snd_alsa_trid.ko` (vendor_dlkm, GPL v2, "VS AudioBridge" /
"Trident ALSA Driver", has BTF type info) runs the TV audio subsystem: two
"MSP" audio DSPs (`aud_dsp1/2_*`), input streams ISTREAM1-4 and output
streams OSTREAM1-2 in DMA-heap buffers, delay lines, I2S outputs (I2SO) and
SPDIF out. HDMI PCM and AC3 are input formats (`AUDIO_HDMI_PCM/AC3`). The
codec takes the I2S output (`dac-src = "I2S"`, `tx-hub-en`). DT node
`audbrg@203042c` (`vs,trid-audio-bridge`, SPI 115 and 113, IOMMU 6); the
module ioremaps:

| Base | Size |
|---|---|
| `0x06400000` | 0x20 |
| `0x06402000` | 0x88, 0x394 |
| `0x06404390` | 4 |
| `0x06406000` | 0xf |
| `0x02031078` | 4 (twice) |

Clocks come from `sunxi_tvtop_clk_get`. Nothing of this is driven on Linux.
Do not read `0x0640xxxx` from Linux before its clocks are known to be on (an
unclocked block can hang the bus). Plan: dump these blocks and the codec
from stock Android (dp shell, read-only) during HDMI input with and without
sound, then decide between replay and a driver.

Measured in stock Android with HDMI input playing sound (2026-11-21, adb
shell only; `E:/HY320F-analysis/2026-11-21/hdmi-audio/sound`):

- AudioFlinger runs a software bridge: input thread `AUDIO_DEVICE_IN_HDMI`
  (48 kHz, 16 bit, 2 ch, period 960) → output thread `AUDIO_DEVICE_OUT_SPEAKER`.
- `/vendor/etc/audio_platform_devices.xml`: `IN_HDMIRX` = card `TridentALSA`
  port 0 (capture); `OUT_SPK` = card `audiocodec` port 0, path `SPK Switch`
  + `HPOUT Switch` On, init `LINEOUT Gain` 7, `HPOUT Gain` 7. The paths
  `hdmirx_owa_pcm_path` / `hdmirx_owa_raw_path` only set TridentALSA
  `OWA PIN SOURCE` (APB / MSP), i.e. what feeds S/PDIF out.
- Clocks on: PLL_AUDIO 4x, codec DAC + ADC, codec/OWA/I2S bus gates, TVFE
  AXI/MBUS/AHB, tvfe1296m. Off: i2spcm0, owa tx/rx, audio-cpu, hdmi-audio.
- The dp shell refuses addresses outside the display driver ("invalid
  paddr"), and regmap debugfs is root-only, so the 0x0640xxxx registers
  could not be read. `/dev/trid_audio` is mode 0777 (ioctl interface).

So on Linux the speaker side is done. What is missing is a capture
device for the HDMI audio: the Trident DSP's input stream from the HDMI
receiver into DMA memory, as `snd_alsa_trid` sets up. A PipeWire loopback
to the speaker then matches stock.

The EDID keeps advertising no audio until playback works; otherwise the
source sends its sound to a silent projector.

## Userspace

PipeWire 1.6 + WirePlumber run for `tv`; Kodi outputs to `PIPEWIRE:Default`
as 2.0 with passthrough off, so AC3 / E-AC3 (also Atmos, as its 5.1/7.1
core) are decoded and downmixed to stereo PCM.

### 2026-12-04: app audio through the MSP DSP

App sound written straight into the codec FIFO sounded thin and metallic;
HDMI-in (through the MSP DSP's DRC/tone/EQ, then I2S into the codec)
sounded right. `sun50i-h726-msp.c` now has a playback PCM (card `H726MSP`,
device 0, 48 kHz S16 stereo) that takes the vendor's path: a ring in the
DT `memory-region` (`0x50000000`, 64 KiB), read by AUDBRG input stream 0,
sent by the AUDIF transmitter ABPO1 into the DSP's DECODER3 (ports
`0x3a`/`0x3b`), mixed with HDMI in MIXER2. `hy320f-audio-route` points the
codec's DAC at I2S when the PCM exists. WirePlumber names it "Speaker" and
prefers it, with volume in software.

Measured on the way:

- Input stream addresses: A[31:28] is `AUDBRG+0x390` bits [7:4] (with
  [3:0] the channel reads elsewhere: loud periodic noise).
- The ABPO DATA word is `ISTREAM1_CONFIG`: nchans [19:16] (0 and 2 =
  stereo, 1 = mono at half the data), width [27:26] (0 here).
- Stopping and restarting the ABPO leaves the channels swapped in about
  one start of three; only an island reset clears it. The driver starts
  the ABPO once after DSP bring-up and keeps it running; without a stream
  the channel loops over 4 KiB of zeros at the end of the pool, and
  START/STOP only re-point the channel. 20 of 20 starts in order since.

Bluetooth speakers need `libspa-0.2-bluetooth` (PipeWire's BlueZ plugin);
without it WirePlumber has no A2DP endpoint and audio devices fail to pair.

## Still open

- HDMI-in audio: needs the TV audio hub path; nothing plays it yet. Our
  development EDID advertises no audio (`protocol.edid_1080p`). Once it
  plays, the EDID should advertise basic audio + LPCM 2.0 only, never
  AC3/E-AC3, so sources decode Dolby themselves.
- 700 ms amplifier settle: still to check by ear (start of sounds cut off?).
