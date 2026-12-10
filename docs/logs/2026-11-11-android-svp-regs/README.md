# SVP / AFBD register pages under stock Android (2026-11-11)

`tools/android-re/svpdump.py` through tvserver's dp shell (adb forward,
read only), all register pages that `main.TSE` and the dp libraries touch:
0x05000, 0x05001, 0x05040, 0x050bf, 0x050c0, 0x05100, 0x05140, 0x051c0,
0x05200, 0x0524c, 0x052c0, 0x052ff, 0x05300 (SVP), 0x05600 (AFBD), 0x06940.

`<page>.txt`: one line per register with a non-zero value in any state:
`addr idle <v> sdr <v> hdr10 <v> [volatile]`.

- idle: player stopped (`kSrcId_VDec`, `kAppStm_NoSignal`)
- sdr / hdr10: `sdr-test.mp4` / `hdr10-test.mp4` from `mkclips.sh`
  playing in TvdVideo (see `appdump-*.txt`; the decoder delivers
  1920x1088 8-bit YUV420 to SVP in both cases)
- volatile: differs between two dumps of the same state (frame addresses,
  counters, statistics)

`hdr-config-diff.txt`: non-volatile registers that differ SDR vs HDR10
(117; 107 of them in the VPROC page 0x05140).
