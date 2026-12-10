# Remote control: IR receiver and Bluetooth

**State (2026-11-10): IR receiver and Bluetooth controller work in Debian.**

## IR receiver

- Vendor DT `s_ir_rx@7040000`: compatible `allwinner,irrx`, SPI 155, pin
  PL10 function 2 (U-Boot already muxes it: R-PIO cfg1 = 0x222222FF), clocks
  from the PRCM (`r_ccu@7010000`).
- PRCM layout matches the H616 R-CCU (IR mod clock 0x1c0 = 0x81000000, IR
  bus gate/reset 0x1cc = 0x10001 as left by U-Boot), so the DT uses the
  mainline `allwinner,sun50i-h616-r-ccu` driver and the IR block uses
  `allwinner,sun6i-a31-ir` (`sunxi-cir`).
- Protocol: NEC. The vendor `cir_param` node accepts 15 address codes
  (0xfe01, 0xfb04, 0x2992, 0x9f00, 0x4cb3, 0xff00, 0xdd22, 0xbc00, 0x4040,
  0xfc03, 0xbf00, ...), i.e. several remote models; one is ours.
- Kernel: `RC_CORE`, `IR_SUNXI`, NEC/RC5/RC6 decoders, `LIRC`.
- **Works (2026-11-10).** The stock remote sends NEC address 0x02;
  scancodes recorded with `ir-keytable -s rc0 -t` are in
  [config/hy320f-ir.toml](../config/hy320f-ir.toml) (arrows, OK, Back,
  Home, Menu, volume, mute, power, mic, focus left/right). The "mouse" key
  sends nothing of its own. Installed as `/etc/rc_keymaps/hy320f.toml` and
  listed for `sunxi-ir` in `/etc/rc_maps.cfg`; logind ignores the Power key.

## Bluetooth

- AIC8800D80 BT is H4 over UART1 (`0x2600400`, SPI 1; vendor btlpm
  `uart_index = 1`), pins PG6-9 (TX/RX/RTS/CTS), `bt_wake` PM2,
  `bt_hostwake` PM3, `bt_rst_n` PM4. `aic8800_bsp` uploads the BT patches
  over SDIO when Wi-Fi comes up.
- DT `uart1` (`snps,dw-apb-uart`, bus-uart1 = APB1 24 MHz, so 1.5 Mbaud is
  exact), alias `serial1` -> `/dev/ttyS1`.
- [tools/btup](../tools/btup): releases the reset, then tries PG6-9 mux
  values (2 first: the hit on the HY320F, then 4, 3, 5, 6, 7) at 1.5 Mbaud and 115200 with an HCI_Reset until
  the controller answers, stores the hit in `/var/lib/hy320f/bt.conf` and
  execs `btattach -P h4`. Debian service `hy320f-bt.service`.
- Kernel: `BT`, `BT_HCIUART_H4`, `BT_HIDP`, `UHID` (BLE remotes via BlueZ
  HoG), `INPUT_UINPUT`.

## Bluetooth controller dies on the first long HCI command (2026-11-10)

`btattach` attaches hci0 (BD address 0C:CD:D0:4F:F1:F1 is read), then
`Opcode 0x0c52 failed: -110` (Write Extended Inquiry Response, 244 bytes, the
first long command) and the controller never answers again, not even after a
PM4 reset; only a power cycle recovers it (reloading aic8800_bsp at runtime
fails: "fail to set AIC_WIFI power state").

Cause (likely): UART1 (0x2600400) ran without hardware flow control. The
DesignWare CPR register reads 0, so 8250_dw never sets UART_CAP_AFE and
`crtscts` only throttles in software (MCR read 0x0B, AFCE clear). At 1.5 Mbaud
a 244-byte packet overruns the controller. Fix: compatible
`allwinner,sun50i-h726-uart` with a CPR value (64-byte FIFO, AFCE), see
`kernel/patches/linux-8250-dw-h726-afce.patch`.

IR remote: all keys arrive (ir-keytable -t). Bigscreen ignores KEY_BACK, so
Back now sends KEY_ESC. Volume keys need an audio driver (none yet).

## Bluetooth remote paired (2026-11-10)

With RTS/CTS on UART1 the controller comes up (hci0 UP RUNNING, ACL MTU
1021:9). Pairing mode on the stock remote: hold a key combo ~5 s (OK + Home,
Back + Home or Home + Menu; one of them worked) until it advertises as
"Bluetooth remote" (29:46:CB:5B:CE:7B, appearance 0x0180, HID 0x1812).

    bluetoothctl --timeout 30 scan on        # while the remote advertises
    bluetoothctl --agent NoInputNoOutput pair 29:46:CB:5B:CE:7B
    bluetoothctl trust 29:46:CB:5B:CE:7B
    bluetoothctl connect 29:46:CB:5B:CE:7B

Input devices: "Bluetooth remote Keyboard" (keys), "... Mouse" (air mouse,
REL + BTN_LEFT), "Bluetooth remote" (consumer). Key usages (HID page 0x0c):

| Usage | Kernel default | hwdb (config/70-hy320f-bt-remote.hwdb) |
|-------|----------------|----------------------------------------|
| 0x041 (OK) | KEY_SELECT | KEY_ENTER |
| 0x224 (Back) | KEY_BACK | KEY_ESC |
| 0x023 (Home) | KEY_UNKNOWN | KEY_HOMEPAGE |
| 0x0de / 0x0df | KEY_UNKNOWN | KEY_PROG1 / KEY_PROG2 |

Unchanged: 0x040 MENU, 0x042-0x045 arrows, 0x030 POWER, 0x0e2 MUTE,
0x0e9/0x0ea VOLUMEUP/DOWN, 0x0cf VOICECOMMAND.

## Keys after boot (2026-11-22)

Symptom: after boot, the first press works, then further presses are lost for
up to about 10 s.

Measured with an evdev/lirc/btmon recorder:

- After boot the remote is not connected over Bluetooth. Its first press goes
  out over IR. The remote then stops sending IR and reconnects over BLE: about
  0.4 s until it advertises.
- **Slow encryption.** BlueZ connected with the stored peripheral latency of 96
  (`/var/lib/bluetooth/*/<remote>/info`, `[ConnectionParameters]`), so the
  remote could skip about 1 s of events at a time. Encryption setup took
  2350 ms. Fix: `config/bluetooth.service.d/hy320f-connect-latency.conf` sets
  `Latency=0` before bluetoothd starts. Encryption then took 189 ms. The remote
  asks for latency 96 again once connected, and the drop-in resets it on the
  next boot.
- **Key stuck in labwc.** `hy320f-homekey` looked for new keyboards only every
  3 s. Its grab came between a press and its release (here 0.14 s after the
  press), so labwc never saw the release. labwc merges keyboards into one
  group, so it then ignored that key from the other keyboards. Fix:
  homekey looks every 0.25 s, opens each node only once, and only grabs while
  no key on the device is down (`EVIOCGKEY`).

After both fixes, the IR press is at 63.69 s, the BLE keyboard exists at
64.80 s and is grabbed 26 ms later, and keys flow from 65.07 s. The remaining
blind spot of about 1.4 s is the remote: 0.4 s until it advertises, 0.2 s
connect and encryption, about 0.5 s HID/GATT setup. During it, the remote
sends no IR. It may buffer those presses and send them in a burst once
connected.
