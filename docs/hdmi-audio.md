# HDMI input audio (reverse engineering, 2026-11-21)

Goal: the HDMI source's sound on the built-in speaker. Stock Android does it
in software: AudioFlinger bridges the capture device `TridentALSA` port 0
(`AUDIO_DEVICE_IN_HDMI`, 48 kHz / 16 bit / 2 ch) to the speaker output
(`audiocodec`). See [audio.md](audio.md) for the speaker side, which Linux
already drives. Missing on Linux is that capture device.

## Sources

- Stock `snd_alsa_trid.ko` (vendor_dlkm, GPL v2, ARM32, BTF type info), in
  `work/vendor-ko/` (untracked, vendor binary).
- `work/vendor-ko/btf.py`: split-BTF reader; `trid-regs.txt` holds the
  recovered register bitfields (`_ABP_DTV_*` unions).
- `work/vendor-ko/emu_trid.py`: runs module functions in unicorn with
  kernel imports stubbed, and logs every access to the ioremapped
  registers. Example (WSL):

      python3 emu_trid.py snd_alsa_trid.ko REG_Init Alsa_AudioBuffer_Config \
          AudioIO_Init AudioOutput_ConfigMemMap:@1,@0 \
          Alsa_Audio_Open:0,@2,1,0 Thal_Alsa_Audio_Capture_Start:0,1

  Log: `work/vendor-ko/emu-capture.txt`.

## Register blocks (from `REG_Init`)

| Global | Phys | Size | Use |
|---|---|---|---|
| `va_msp_ctl` | `0x06400000` | 0x20 | MSP DSP 1/2 ports: write `+0x0c`/`+0x14`, read `+0x10`/`+0x18` |
| `va_dbp_dtv` | `0x06402000` | 0x88 | "AudIf": interface streams (I2S out, S/PDIF in/out, ABP out, delay lines) |
| `va_audio_brg` | `0x06404000` | 0x394 | bridge: DMA loop buffers (memory <-> streams) |
| `va_high_addr_ctl_reg` | `0x06404390` | 4 | upper address bits while a buffer address is written |
| `va_audio_top_clk` | `0x06406000` | 0xf | block clock enables |
| `va_sw_reg1/2` | `0x02031078`, `0x02032078` | 4 | in the codec's ADC regions |

AudIf (`0x06402000`): `+0x00` interrupt status, `+0x04` interrupt
enable/mode, `+0x08` interrupt mask, ABP outputs 1-3 at `+0x1c/+0x24/+0x2c`,
S/PDIF out `+0x30`, S/PDIF in 1/2 at `+0x34`/`+0x44`, delay lines
`+0x54`-`+0x64`, S/PDIF out clock `+0x68`, channel status `+0x78`.

Bridge (`0x06404000`, addresses: 24 bits, see below): delay-line write loop buffers from `+0x000`,
**ostream n (capture, memory written by hardware) at `+0x100 + n*0x40`**,
delay-line read buffers from `+0x180`, istream n (playback) at
`+0x280 + n*0x40`; `+0x384` global interrupt enable, `+0x388` per-stream
interrupt enable, `+0x38c` interrupt status (write 1 to clear),
`+0x390` high address.

Naming: istream = memory -> bridge (playback towards I2S out), ostream =
bridge -> memory (capture, "WLB" write loop buffer).

## Init (probe: `AudioIO_Init`)

    06406000 |= 0x700            block clocks
    0640600c  = 0x001a5e00, then |= 0x01000000
    06404384 |= 1                bridge interrupt enable

IRQs: bridge = DT interrupt 0 (SPI 115), AudIf "abp_dtv" = interrupt 1
(SPI 113). Buffers: one 0x60000 dma-heap buffer, split into ISTREAM1-4 and
OSTREAM1-2 (`AudioOutput_ConfigMemMap`); the stock DT routes the bridge
through IOMMU master 6 (`iommus = <&iommu 6 1>`), so stock programs IOVAs.

## HDMI capture (port 0): open + `Thal_Alsa_Audio_Capture_Start(0, 1)`

Capture runs `Trid_Audio_Output_SPDIF_Input(0, 0, 2, 2)`: ostream 0 fed by
S/PDIF input 1. The DSPs are not involved (the kernel only programs them
for the delay lines). Emulated register writes, with the DMA buffer at
0x80000000 in the emulator:

    06402034 = 0; 06402038 = 0            S/PDIF in 1 reset
    06402000 = 00300052                   clear interrupt status
    06402008 = 00000400                   interrupt mask
    06402004 |= 00300052                  interrupt enable
    06404390 = 00000080                   high address = phys[31:24] & 0xf0
    06404100 = 00004000                   ostream0 start
    06404104 = 00004fff                   ostream0 end (start + size - 1)
    0640410c = 00000040                   interrupt length
    06404110 = 00002207                   control
    06404390 = 0
    06404388 |= 0x10                      ostream0 interrupt enable (bit n+4)
    0640438c  = 0x10                      clear its status
    06404114 = 1, then 0                  flush
    06402038 = 00003000                   S/PDIF in 1 config
    06402034 = 90000000                   S/PDIF in 1 enable

Register fields (BTF): `ISTREAM1_CONFIG` count_startval[15:0] nchans[19:16]
pause[20] width[27:26] swap8[28] swap16[29] count_reset[30] enable[31];
`STATUS` has per-stream count/error IRQ bits and `msp_dspfw_irqs0-11`;
`MSP_STATUS2` reports S/PDIF rx1/rx2 sync, PCM indication, burst/AC3
detection. Full list in `work/vendor-ko/trid-regs.txt`.

## On Linux

The HDMI replay (`tools/hdmi/rxreplay.py`) already deasserts the audio
AHB/AXI/core resets (CCU `0xd64` bits 16-23) and turns on the TVFE clocks,
so with HDMI running the block should be clocked. Never touch `0x0640xxxx`
without that (an unclocked access can hang the bus).

### Measured on Linux (2026-11-21, HDMI 1080p60 running)

- Readable without hangs once the top clock init above is written. Reset
  values: AudIf `+0x68` = `034bc000`, `+0x6c` = `04000000`; MSP
  `0x06400008` = `80000000`. MSP data ports (`+0x10`/`+0x18`) may pop a
  FIFO when read; the dump script skips them.
- IOMMU `0x02010000` bypass register `+0x30` = `0x7c`: masters 2-6 bypass,
  so the bridge (master 6) takes physical addresses on Linux.
- **The ostream start/end registers keep only bits [23:0].** `0x06404390`
  holds phys[31:28] (bits [7:4]; measured 2026-12-04 for istreams too,
  where [3:0] made the channel read elsewhere), and stock clears it after
  the write. So a buffer must have phys[27:24] = 0 (0x40,
  0x50, 0x60 or 0x70 followed by 0 in the second hex digit). CMA here is
  `0x65000000-0x78ffffff` and returned `0x65060000`, which does not fit.
  Order-4 GFP_DMA32 pages: none fitted in 182 tries before allocation
  failed (about 78 MB free with the launcher running).
- `kernel/drivers/sound/audcap-buf/` (test module, not a driver) claims
  64 KiB at `0x50000000` with `alloc_contig_range` (migrates what is
  there), fills it with `0xa5`, and exposes `debugfs audcap/{phys,buf}`.
  A real driver needs the same constraint: a DT reserved-memory region in a
  fitting window, or IOMMU translation for master 6 like stock.
- `tools/hdmi/audcap-test.py SECONDS` runs the stock open/start sequence on
  ostream 0, polls the bridge and AudIf, closes, and reports the ring. With
  our EDID (no audio), all registers read back as written, the stream
  status stayed 0, and all 4096 bytes were still `0xa5`: the DMA never
  ran, as expected when the source sends no audio.

- EDID with audio: `protocol.py --edid FILE --audio` (basic audio, LPCM
  2 ch 48 kHz 16 bit, FL/FR; edid-decode PASS), published with
  `mcu-edid.py write 0 FILE` and a cable replug. The source then offered
  the projector as a sound output and played to it. Still nothing: ring
  untouched, no stream status. The receiver LINK page (`0x06840000`, byte
  registers) holds the AVI InfoFrame at `0x113` but no audio InfoFrame
  (`84 01 0a`) in the first 8 KiB. Between silence and playing, only
  counters changed (`0x0ca`, `0x168-0x16f`, `0x969-0x96f`,
  `0x1168-0x116f`). `hdmid` still publishes the no-audio EDID at start.

The receiver's audio side is set up at run time by stock userspace,
not by the replayed pages: `lib_dp_hdmirx.so` (`HdmirxAudio::AudioMonitor`,
`TV303_Drv/hdmirx_drv_audio.c`) computes an audio PLL from TMDS clock, N
and CTS, and has `hdmirx_drv_audio_init_apll`, `power_up_apll`,
`set_apll`/`update_apll`, `reset_audio_block`, `pd_reset`,
`enable_output`, `i2s_enable_output`, `fifo_flush`, and
`get_audio_packet_present_state`. The APLL bank is `0x06880000` (as in
`tools/hdmi/check-rx-native.py`).

Stock call chain (`lib_dp_hdmirx.so`, Thumb): `HdmirxPort::Reset` and
`StateMachineTask` → `reset_audio_block` → `init_apll` → `power_up_apll`;
`IrqProcess`: N/CTS change (bit 17) → `get_n_cts`, `get_fs_from_cs`,
`get_apll_stable`, `get_type`, `reset_prev_n_fs`; bit 23 →
`i2s_enable_output(1)`; error bits 18-21 (11 times) → `pd_reset`;
`ProcessAsp` / `SetMute` → `enable_output`. `AudioMonitor` (periodic) →
`set_apll` and the HBR / no-InfoFrame / N-CTS patches. `phy_init` (in our
replay) calls `power_down_apll`.

`work/hdmi/emu_rxaud.py` (untracked; unicorn, byte-register helpers in
Python, seeded with a live phy/link snapshot) runs these. Results:

- Live N = `0x1800` (6144), CTS = `0x24414` (148500) at LINK `0x45-0x4a`:
  48 kHz at 148.5 MHz. So the receiver does get the source's audio clock
  packets. LINK `0x4b` bit 0 = APLL stable, `0x40` = output enables
  (stock: bit 2 I2S, [2:0] = 7 all), `0x15f` [6:4] fs index, `0x36a` audio
  FIFO read pointer, `0x043` bit 0 FIFO flush, `0x002` bits 5/6 audio
  power-down resets.
- `reset_audio_block` + `set_apll` + outputs, as byte writes:
  `tools/hdmi/rxaud-on.py`. APLL +0x00 = `0d326667`, +0x04 = `50000003`
  → `50001013` → `50001012` → `50001010` (bits 0/1 = power-down/reset),
  +0x0c = `40180000` then `60180000`, +0x10 = 3. LINK `0x002` ends at
  `0x07` (was `0x6e` after the replay), video unaffected.
- After it (2026-11-21, sound playing): LINK `0x36a` advances (it was 00
  in every earlier snapshot) and `0x4b` = `0x31`. **The receiver now
  outputs audio.** The TV audio block still saw nothing: AudIf status 0,
  ring untouched.

Missing: the path from the receiver's audio output into AudIf S/PDIF in 1
(or whichever AudIf input stock uses). Candidates: `sw_reg1/2`
(`0x02031078`/`0x02032078`, both read `0x50`), an AudIf input select, a
TVTOP clock. Reference: stock's live state. `/dev/trid_audio` (0777)
ioctl `0xC0084600` = `REG_Read` on `{u32 addr; u32 val}`, limited to the
module's blocks: a read-only way to dump AudIf/bridge/sw_reg in Android
while HDMI audio plays.

Still open:

1. Dump the audio blocks in stock Android with HDMI audio playing (via the
   `REG_Read` ioctl), diff against Linux.
2. Rerun the capture test with sound playing.
3. A small driver: ALSA capture card on ostream 0, then a PipeWire loopback
   to the speaker.
