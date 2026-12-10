# USB serial console (no UART needed)

**State (2026-11-10): works on hardware, dual role.** `USBCON=1 kernel/build.sh`
gives a root shell over the adb USB cable. The same USB-A socket also works as a
host: a USB keyboard was used on the screen console (see "Dual role" below).

## Hardware description

The H726 USB0 block matches the mainline A523 driver:

- musb controller at 0x4100000; the live DT `udc-controller@4100000` uses SPI 32.
- PHY control at 0x4100400 and PMU0 at 0x4101800.
- Vendor clock header: OTG gate is 0xa8c bit 8, OTG reset is 0xa8c bit 24, and
  the USB PHY0 reset is 0xa70 bit 30.

The musb node uses `dr_mode = "otg"` with `CONFIG_USB_MUSB_DUAL_ROLE`. With no
ID pin the PHY starts in device mode with VBUS assumed present. Host mode is
not served by musb: see "Dual role" below.

`/init` builds a configfs gadget: VID:PID 1d6b:0104, serial `hy320f-mainline`,
one CDC-ACM function. It then runs `sh -i` on `/dev/ttyGS0` in a respawn loop.
The screen shows the UDC state and a 15-minute countdown to the automatic
reset. `reboot -f` in the shell returns to Android sooner, because the slot-B
one-shot is used up.

## Using it

Windows binds the built-in `usbser` driver. The port shows up as
"Serielles USB-Gerät (COMn)" with InstanceId
`USB\VID_1D6B&PID_0104&MI_00\...` (COM5 on this PC). Open it with PuTTY
(Serial, COMn; the speed setting does not matter) or from PowerShell:

```powershell
$p = New-Object System.IO.Ports.SerialPort 'COM5',115200; $p.DtrEnable = $true; $p.Open()
$p.Write("uname -a`n"); Start-Sleep 1; $p.ReadExisting(); $p.Close()
```

## First run (flashed 2026-11-10 01:16:30)

COM5 appeared about 8 s after `fastboot reboot`. The UDC state was `configured`,
and the shell answered at uptime 14 s with all 4 CPUs online and
MemTotal 938124 kB. Captured state is in `docs/logs/2026-11-10-usbcon/`:
dmesg, iomem, interrupts, clk_summary, cpuinfo, partitions and the platform
device list. Nothing was deferred. The only errors came from the built-in
legacy `g_mass_storage`, which claimed the UDC first and failed. It is now
disabled in the fragment.

## USB1 host and the single USB-A socket (2026-11-10)

The projector has **one** USB-A socket. The PC console uses it through an A-to-A
cable, with VBUS supplied by the PC.

Vendor DT:
- `usbc0` has `usb_port_type = 0` (device only) and `usb_detect_type = 1`.
- `usbc1` is enabled, with `ehci1@4200000` (SPI 33) and `ohci1@4200400` (SPI 34).
- `usb0-vbus` and `usb1-vbus` are both `regulator-fixed` with no GPIO, so no
  software-switched VBUS exists on either port.

Mainline run (flashed 01:32:41, `USBCON=1` with PHY1 + EHCI1/OHCI1): the
EHCI/OHCI root hubs came up cleanly (one port each), and the USB0 gadget shell
kept working alongside them.

Test: with the PC unplugged, a phone was plugged into the socket. Kernel
messages and USB device changes were shown on screen. **Nothing enumerated, and
the phone showed no charging.** So USB1 is not wired to the external socket
(it presumably goes to an internal device), and the socket gets no 5 V from the
board in this state. Host use of the socket would need USB0 in host mode plus
a VBUS source, which has not been found yet. Never enable that while a PC is
connected.

### Android side (read over adb, 2026-11-10)

`/sys/devices/platform/soc@3000000/10.usbc0` (vendor "otg manager") exposes
`otg_role` (root-writable; currently `usb_device`), plus root-only `usb_host`,
`usb_device`, `usb_otg` and `usb_null`, and a `typec` directory. Android sets
`persist.sys.usb0device=1` (probably the projector's USB debugging / "device
mode" setting), and the UDC `4100000.udc-controller` is `configured` for adb.

So the single socket is USB0. Android switches its role at runtime: device
(musb, adb) or host (EHCI0/OHCI0 at 0x4101000 via the PHY0 route), and thumb
drives work in host role. Still unknown is how 5 V reaches the socket in host
role: `usb0-vbus` has no GPIO, and under mainline (device role) a phone
plugged into the socket got no power. Next step: watch Android's host role
with the PC unplugged (stick works? phone charges?), and find the vendor
driver's VBUS enable (PHY/PMU register or a pin) before enabling host role
in mainline.

### Socket 5 V: candidate enable pin PL3 (2026-11-10)

The user reports that a phone **charges** from the socket under Android even in
device mode (USB debugging on), but not under mainline. So Android switches on
a 5 V rail that mainline leaves off.

The vendor DT fan node (`compatible = "htc,pwm-fan"`, `gpios { cam-usb-power-gpio =
<&r_pio 0 3 0>; }`) points at **PL3, active high**, on the R-PIO
(`allwinner,sun50iw15-r-pinctrl` at 0x07022000). Its `battery` subnode
(disabled) reuses the same pin as `power-hold`. Other R-PIO pins: PL2 is the
audio PA, PL4 the power key (active low), and PL0/PL1 bank 1 is Wi-Fi/BT.

Plan: on the USB console, read the R-PIO bank L config/data registers (A523
layout: cfg 0x07022000 + 4 bits per pin, data 0x07022010), then drive PL3
high and check whether a phone charges from the socket. Android keeps this rail
on while the PC is connected, so matching it is no worse than stock.

**Confirmed on hardware (2026-11-10, USBCON run flashed 01:50:41):** U-Boot leaves
R-PIO bank L as CFG0 `0x11FF1F22` (PL3 = output) and DAT `0x000000C0` (PL3
low; PL6/PL7 high). Writing DAT = `0xC8` (PL3 high) from the USB shell made a
phone **charge** from the socket. **PL3 is the USB socket 5 V enable.**

Other bank L registers as left by U-Boot: CFG1 `0x222222FF`, CFG2 `0x22222222`,
DRV `0x01110110`/`0x11111211`/`0x11111111`, PULL `0x00100005`, and 0x30 =
`0x000FFFFF`.

For mainline: model PL3 as a `regulator-fixed` with `gpio = <&r_pio 0 3
GPIO_ACTIVE_HIGH>`, used as USB0 `usb0_vbus` (host role) / always-on, once the
H726 R-PIO pinctrl driver exists (or via a minimal GPIO driver for bank L).
Android keeps this rail on even in device role with a PC attached.

## Dual role: console by default, host on demand (2026-11-10)

The PHY is the D1/A523 "dual route" type (`phy0_dual_route` in
`phy-sun4i-usb.c`). In host mode the driver clears `OTGCTL_ROUTE_MUSB`, which
routes PHY0 away from musb to the EHCI0/OHCI0 pair at 0x4101000/0x4101400
(live DT SPI 30/31). Android uses the same controllers for thumb drives. So the
DT needs both musb (device side) and `ehci0`/`ohci0` with `phys = <&usbphy 0>`
(host side). CCU: USB0 clock 0xa70 (gate b31, mux b24), bus gates 0xa8c b0
(OHCI0) and b4 (EHCI0), resets 0xa8c b16/b20.

USBCON `/init`:

- drives PL3 high at boot (socket 5 V on, as Android does);
- installs `usbhost` and `usbdev`, which write `host` / `peripheral` to
  `/sys/bus/platform/devices/musb-hdrc.*/mode`. `usbhost` also raises the
  console loglevel and prints `[usb] ...` on the screen whenever the device
  list in `/sys/bus/usb/devices` changes;
- switches to host by itself if no PC has enumerated the gadget within 45 s.
  So: boot with the PC cable for the shell, or without it for host mode.

Runs:

1. musb `mode` switch only (commit 6112f25): the shell worked
   (`b_peripheral`, PL3 = 0xC8), `usbhost` dropped the PC link, but a stick
   showed nothing: the PHY had been rerouted to the then-missing EHCI0/OHCI0.
2. With EHCI0/OHCI0 (commit 1c282c8, flashed 02:12:25), booted without the PC:
   the board switched to host after 45 s and a USB keyboard worked on the
   screen console.
3. Same boot, a hub/dock plugged in afterwards (screen photos, uptime
   ~255-298 s). All on bus 5 (EHCI0, high speed):
   - hub `5-1` (5 ports) with a second hub `5-1.2` (4 ports) behind it;
   - CDC-NCM Ethernet at `5-1.2.1`: `cdc_ncm` registered `eth0`
     ("CDC NCM (NO ZLP)", rx/tx_max 16384);
   - card reader `5-1.2.4` (NORELSYS 1081): `sda`/`sdb`, no cards inserted;
   - another device at `5-1.5`;
   - thumb drive at `5-1.4`: one `device descriptor read/64, error -71`, then
     it enumerated: `sdc`, 31129600 x 512 B (15.9 GB), partition `sdc1`.

So hubs, usb-storage and a USB Ethernet adapter all bind on the socket. Not
yet checked: Ethernet link/DHCP and traffic, mounting a partition (the
initramfs mounts nothing on purpose), full-speed devices through OHCI0, and
switching back to device mode with `usbdev`.
