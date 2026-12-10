# Power off and power on

Status 2026-11-22: fixed in the kernel and confirmed on the device. The
driver `kernel/drivers/soc/sunxi/sun50i-h726-fake-poweroff.c` (DT node
`fake-poweroff@7090108`, kernel #2 of 2026-11-22) turns power off into the
stock fake power off. Launcher Power → Power off, then the remote's power key,
boots Linux again.

Earlier stopgaps, both removed: a `system-shutdown` hook did not work (it runs
only after umount, and `/` is a loop image on the exFAT stick). A
`systemd-poweroff.service` drop-in (arm the flag, then `SuccessAction=reboot-force`)
worked until the driver replaced it.

## Symptom

After a power off from Linux, neither the power button nor the remote turns
the projector back on. Only unplugging and replugging the power works.

## Cause

Linux powers off through PSCI `SYSTEM_OFF`. The mainline DT has no
`system-power-controller` and no RTC node, so this is the only path.

- Stock BL31 (`work/bl31/monitor.bin`): `plat_aw_system_off` passes the
  request to the SCP (arisc). Its error string is "Sunxi System Off: SCP error".
- The SCP cuts power for real.
- The power button is not the PMIC's PWRON pin. It is SoC GPIO **PL4**
  (`box_start_os0.power_key` in the vendor DT). The IR receiver is on PL10.
- With the SoC unpowered, nothing watches PL4 or the IR receiver. The AXP1530
  only powers up again when DC comes back.

Stock Android never powers off for real. It uses a **fake power off**, which
is a reset with a flag:

1. The stock kernel's sunxi RTC driver writes a flag to RTC general-purpose
   register `gpr_fake_poweroff_pos = 2`. That register is at `0x07090108`.
   Then it resets.
2. Stock U-Boot reads it early. The function at `0x4a0090dc` in
   `work/bl31/u-boot.bin` reads GPR2 with `0x4a002168(2)`, which reads
   `(0x01c24040 + 2) << 2`. It prints `start_mode: %x`.
3. If `start_mode` is **2 or 0xe**, U-Boot prints "enter fake poweroff". It
   sets up the CEC wake flags and hands over to the standby path. That path
   uses U-Boot's own DT: PL4 key with a 0x32 debounce, the `cir_param` IR
   power codes, and the `standby_param` rails.
4. A key press wakes the projector. U-Boot then boots normally on the current
   slot.

On a cold boot (`start_mode` 0), `box_start_os0.start_type = 1` lets the
device boot straight away. This is why replugging the power works.

## Fix

On power off, write `2` to `0x07090108`, then reset through PSCI
`SYSTEM_RESET`, not `SYSTEM_OFF`.

1. Test it by hand:
   ```
   sync; busybox devmem 0x07090108 32 2; reboot -f
   ```
   **Tested 2026-11-22:** the screen went dark, and the remote's power key
   booted Linux again. Before the test, GPR2 read `0xF` (cold boot). After
   the wake it read `0xF` again: U-Boot rewrites the flag, so normal reboots
   do not fall into standby.
2. Proper fix (`kernel/drivers/soc/sunxi/sun50i-h726-fake-poweroff.c`,
   DT node `fake-poweroff@7090108`, hooked up in `build.sh`): a small kernel sys-off handler, registered as the power-off
   handler with a priority above PSCI. It writes the GPR, then calls
   `do_kernel_restart()`. Its DT node is a child of, or a reference to,
   RTC `0x07090000`. Userspace keeps calling `poweroff` as usual
   (Linux-first).

Open points:

- The value that stock Linux writes. U-Boot accepts 2 and 0xe. 2 matches the
  register index and is the expected value.
- Whether the Bluetooth remote can wake the device. Probably not. In standby
  the IR power key and the button are the wake sources.
