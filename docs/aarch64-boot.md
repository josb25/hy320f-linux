# Booting a 64-bit (AArch64) mainline kernel through the stock HY320F boot chain

Status 2026-11-09: **derived from firmware and source analysis; not yet tested on hardware.**

The H726 runs its whole stock stack in AArch32 (boot0 → BL31 → 32-bit OP-TEE →
32-bit U-Boot → 32-bit Linux 5.15). The independent H726 port
([hoangphi01/h726-customOS](https://github.com/hoangphi01/h726-customOS)) concluded
that "entering AArch64 on this SoC is unsolved" and built a 32-bit kernel. The
analysis below shows the stock chain already contains a supported AArch64
handoff. It is selected by one string in the vendor_boot header.

## 1. BL31 can enter an AArch64 kernel

Evidence: this unit's `monitor` (BL31) item from the boot package at disk
offset 12582912 (`v2.5(debug):bee56e635`, run address 0x48000000, AArch64 code).

* SMC `0x8000ff04` (`ARM_SVC_RUNNSOS`, SMC32 fast call) is dispatched through the
  jump table at 0x4800e314 (index = fid + 0x7fff00fc) to 0x480024f8, which calls
  `prepare_entry(pc = arg1, dtb = arg2, mode = arg3, el2 = 0)` at 0x48007c88.
* `prepare_entry`:
  * `mode == 0` → SPSR `0x1d3` (AArch32 SVC, A/I/F masked); r2 = DTB.
  * `mode == 1` → SPSR `0x3c5` (AArch64 EL1h; `0x3c9` EL2h when the 4th
    argument is set); x0 = DTB.
  * then clears SCTLR_EL1.M/C, `cm_init_context` and ERET.

This matches the public Allwinner ATF `prepare_nonsec_os_entry()` and
SyterKit's T527 BL33, which boots a 64-bit kernel from a 32-bit stub with the
same call (`arm_svc_run_os(kernel, dtb, 1)`).

## 2. The stock U-Boot chooses the path from the vendor_boot header name

Vendor U-Boot 2018.07 (brandy, `cmd/bootm.c` `check_os_run_arch()`):

```c
sunxi_set_force_32bit_os(0);
if (!sunxi_probe_secure_monitor()) return;          // H726 has BL31
active_name = vendor_hdr ? vendor_hdr->name : hdr->name;
if (strstr(active_name, "arm64")) return;            // 64-bit: keep 0
if (strstr(active_name, "arm")) sunxi_set_force_32bit_os(1);
```

and `arch/arm/lib/bootm.c` `boot_jump_linux()`:

```c
if (sunxi_probe_secure_monitor() && sunxi_get_force_32bit_os() == 0)
        sunxi_smc_call_atf(ARM_SVC_RUNNSOS, kernel_entry, dtb, 1);  // -> AArch64
else
        kernel_entry(0, machid, dtb);                               // AArch32
```

The stock `vendor_boot_a` header name is **`arm`**, which forces the 32-bit jump.
A vendor_boot whose name contains `arm64` (we use `hy320f-arm64`) takes the BL31
path with mode 1.

## 3. Load addresses

`android_image_get_kernel_addr()` uses `vendor_hdr->kernel_addr`. Stock is
`0x40008000`: env `boot_normal` reads the boot image to `0x40007000`, so a 32-bit
zImage runs in place right after the 4 KiB header. arm64 needs a 2 MiB aligned
base, and `bootm_load_os()` resets the board ("new format image overwritten")
when the kernel target overlaps the boot image blob. The blob runs from
`0x40007000` up to the Image end (≈`0x41b14000`). So:

* kernel `0x42000000`, above the blob;
* DTB `0x44000000`, the stock `CONFIG_SUNXI_FDT_ADDR`. U-Boot copies the DTB to
  env `load_dtb_addr`, which defaults to the vendor dtb_addr; stock env_a does not
  set it;
* ramdisk `0x44100000`;
* vendor_boot staged by U-Boot at `0x49000000`.

`build.sh` and `pack.sh` assert both constraints: blob end ≤ kernel, and
kernel + BSS ≤ DTB.

## 4. What U-Boot still does for us

The DTB is loaded from vendor_boot and passes through U-Boot's normal fixups
(memory node, memreserve for BL31/OP-TEE/splash). That is better than the
appended-DTB approach, which has no fixups. Our DTS still carries conservative
`no-map` reservations as a safety net. `androidboot.dtbo_idx` is omitted
from our vendor cmdline, so no stock DT overlays are merged into the mainline
DTB. The kernel command line is forced by `CONFIG_CMDLINE_FORCE`.

## Open risks (to be settled by the first serial-console test)

* U-Boot fixups or DTBO handling may choke on a non-vendor DTB, or the
  initrd checksum routine (`CONFIG_SUNXI_INITRD_ROUTINE`) may disagree.
* (Settled by disassembly.) The shipped U-Boot (2018.07-ge35d1179, 2025-11-10)
  matches the source: the name check is at `0x4a00a3b6`–`0x4a00a5a8`
  (`strstr(name,"arm64")`, else `strstr(name,"arm")` → "force run 32bit os").
  The jump at `0x4a00169e` is `r0=0x8000ff04, r1=kernel, r2=dtb, r3=1; blx smc`.
  BL31 itself is entered with EL2 flag 0 by its RUNNSOS handler.
* PSCI CPU_ON for AArch64 secondaries is untested (`nr_cpus=1` is the
  fallback).
