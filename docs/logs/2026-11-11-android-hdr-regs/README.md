# Live register dumps under stock Android (2026-11-11)

Read with `tools/android-re/dptelnet.py dump` through tvserver's dp shell
(`adb forward tcp:1234 tcp:1234`, no root, read only). Clips from
`tools/android-re/mkclips.sh` (same content, 4K HEVC Main10), played with
`com.softwinner.TvdVideo`.

| File | State |
|---|---|
| `idle-*` | no video (`kSrcId_Dummy`) |
| `sdr-*` | sdr-test.mp4: `kHdrScheme_Sdr`, BT.709 |
| `hdr10-*` | hdr10-test.mp4: `kHdrScheme_Hdr10`, BT.2020 NCL, mastering 1000 cd/m2, MaxCLL 1000 / MaxFALL 400 |

`*-vproc.txt` = 0x05140000-0x05141000 (VPROC page with the HDR block),
`*-afbd.txt` = AFBD 0x05600000+, `idle-tvdisp.txt` = 0x05700000+.
In both cases the decoder hands SVP 1920x1088 8-bit YUV420 (`app dump`).
