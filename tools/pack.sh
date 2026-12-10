#!/bin/bash
# Wrap out/Image + out/sun50i-h726-hy320f.dtb into Android v4 boot and
# vendor_boot images that the stock HY320F U-Boot will start in AArch64.
#
# Why this works (see docs/aarch64-boot.md):
#   * U-Boot check_os_run_arch(): vendor_boot "name" containing "arm64" (or not
#     containing "arm") leaves force_32bit_os = 0, so boot_jump_linux() calls
#     BL31 SMC 0x8000ff04 (RUNNSOS) with mode 1 instead of jumping in AArch32.
#   * BL31 (v2.5 bee56e635, entry at 0x48007c88) then ERETs to the kernel in
#     AArch64 EL1h (SPSR 0x3c5) with x0 = DTB.
#   * env boot_normal reads the boot image to 0x40007000 and bootm moves the
#     kernel to vendor_boot kernel_addr. arm64 needs a 2 MiB aligned base, and
#     bootm resets the board ("new format image overwritten") if the target
#     overlaps the boot image blob [0x40007000, 0x40008000 + kernel]. So the
#     kernel goes to 0x42000000 (above the blob) and the DTB to 0x44000000
#     (the stock CONFIG_SUNXI_FDT_ADDR); vendor_boot is staged at 0x49000000.
#
# Usage (on Linux or WSL2 with mkbootimg installed):
#   OUT=./out/usbcon ./tools/pack.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/../out}"   # OUT=.../out/smoke for the smoke-test variant
command -v mkbootimg >/dev/null || { apt-get install -y -qq mkbootimg >/dev/null; }

# Empty vendor ramdisk (cpio trailer only): the shell lives in the built-in initramfs.
tmp=$(mktemp -d)
( cd "$tmp" && printf '' | cpio -o -H newc 2>/dev/null ) > "$OUT/empty.cpio"
rm -rf "$tmp"

mkbootimg --header_version 4 \
	--kernel "$OUT/Image" \
	--os_version 14.0.0 --os_patch_level 2024-06 \
	--output "$OUT/boot-hy320f-arm64.img"

# init_boot (generic ramdisk slot in the GKI layout): valid header, empty ramdisk,
# so nothing from Android overrides the built-in initramfs /init.
mkbootimg --header_version 4 \
	--ramdisk "$OUT/empty.cpio" \
	--os_version 14.0.0 --os_patch_level 2024-06 \
	--output "$OUT/init_boot-hy320f-arm64.img"

mkbootimg --header_version 4 \
	--pagesize 2048 \
	--base 0x40000000 \
	--kernel_offset 0x02000000 \
	--ramdisk_offset 0x04100000 \
	--dtb_offset 0x04000000 \
	--tags_offset 0x00000100 \
	--board hy320f-arm64 \
	--vendor_cmdline "" \
	--dtb "$OUT/sun50i-h726-hy320f.dtb" \
	--vendor_ramdisk "$OUT/empty.cpio" \
	--vendor_boot "$OUT/vendor_boot-hy320f-arm64.img"

python3 - "$OUT/vendor_boot-hy320f-arm64.img" "$OUT/boot-hy320f-arm64.img" <<'PY'
import struct, sys
v = open(sys.argv[1], 'rb').read(2128)
assert v[:8] == b'VNDRBOOT'
ver, page, kaddr, raddr, rsize = struct.unpack_from('<5I', v, 8)
cmd = v[28:28+2048].split(b'\0')[0]
tags, = struct.unpack_from('<I', v, 2076)
name = v[2080:2096].split(b'\0')[0]
hsize, dtbsize = struct.unpack_from('<II', v, 2096)
dtbaddr, = struct.unpack_from('<Q', v, 2104)
print(f"vendor_boot v{ver} page={page} kernel_addr={kaddr:#x} ramdisk_addr={raddr:#x} dtb_addr={dtbaddr:#x} dtb={dtbsize} name={name!r} cmdline={cmd!r}")
assert kaddr == 0x42000000 and dtbaddr == 0x44000000 and raddr == 0x44100000
assert b'arm64' in name, "U-Boot would force a 32-bit jump"
b = open(sys.argv[2], 'rb').read(64)
assert b[:8] == b'ANDROID!'
ksize, rdsize = struct.unpack_from('<II', b, 8)
# brandy android_image_get_end(): header and payloads aligned to 2 * vendor page.
al = lambda x: (x + 2*page - 1) // (2*page) * (2*page)
blob_end = 0x40007000 + al(4096) + al(ksize) + al(rdsize)
print(f"boot kernel_size={ksize} blob=[0x40007000, {blob_end:#x})")
assert blob_end <= kaddr, "kernel_addr overlaps the boot image blob: bootm would reset"
assert blob_end <= 0x49000000
PY
sha256sum "$OUT"/boot-hy320f-arm64.img "$OUT"/vendor_boot-hy320f-arm64.img "$OUT"/init_boot-hy320f-arm64.img
