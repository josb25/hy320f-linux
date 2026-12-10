#!/usr/bin/env python3
"""Build boot_b for test 1 (ref32): stock boot_a with only the kernel replaced.

  pack_ref32.py STOCK_boot_a.img zImage-dtb out.img

Same method as the reference port's boot_hb.img: copy the stock Android boot
image (v4) whole and overwrite only [4096, 4096 + kernel_size) with our kernel,
zero-padded to the stock kernel_size. The header, the size and everything else
stay byte-identical, so stock U-Boot runs it exactly like stock: vendor_boot
(cloned from slot a, name "arm") forces the AArch32 jump to 0x40008000 and
the zImage runs in place.
"""
import hashlib
import struct
import sys

src, zimg, out = sys.argv[1:4]
boot = bytearray(open(src, 'rb').read())
assert boot[:8] == b'ANDROID!', 'not an Android boot image'
ksize, rsize, ver = struct.unpack_from('<II', boot, 8) + (struct.unpack_from('<I', boot, 40)[0],)
assert ver == 4, f'boot header v{ver}, expected 4'
z = open(zimg, 'rb').read()
assert z[0x24:0x28] == b'\x18\x28\x6f\x01', 'not an ARM zImage (magic 0x016f2818)'
if len(z) > ksize:
    sys.exit(f'zImage-dtb ({len(z)}) larger than the stock kernel slot ({ksize})')
boot[4096:4096 + ksize] = z + bytes(ksize - len(z))
open(out, 'wb').write(boot)
print(f'stock kernel slot {ksize} bytes, ramdisk {rsize}; zImage-dtb {len(z)} bytes padded')
print(f'{out}: {len(boot)} bytes sha256 {hashlib.sha256(boot).hexdigest()}')
