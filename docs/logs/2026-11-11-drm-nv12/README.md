# Native DRM NV12 test — passed, 2026-11-11

Kernel 6.18.62 #88; opt-in `h726_afbd.video=1`, slot B one-shot.
Operator confirmed bars -> white -> black -> bars and the desktop returned.

- `flash.log`: identities, prechecks, four successful writes and reboot.
- `result.json`: built-image hashes and outcome.
- `drm-nv12-kernel.txt`: running kernel and cmdline.
- `drm-nv12-run.log`: KMS TEST_ONLY results, frame sequence, RGB restore.
- `drm-nv12-before.txt` / `drm-nv12-after.txt`: DRM state before/after.
- `drm-nv12-dmesg-before.txt` / `drm-nv12-dmesg-after.txt`: kernel logs.
- `drm-nv12-restored-regs.txt`: register survey after restoration.
- `boot-control.txt`: read-only verification of consumed one-shot/fallback.

The test utility exited 0, the video plane is detached again, and Debian
remains running. Smooth decoded-video playback/HDR are not established.
