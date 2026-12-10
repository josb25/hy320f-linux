# Wi-Fi (AIC8800D80 on SDIO)

**State (2026-11-10): works in Debian.** The initramfs brings the module up
(card found on the first try), Debian inherits the loaded driver. `iw dev
wlan0 scan` lists ~20 networks on 2.4 and 5 GHz (best -36 dBm). iwd does
not start yet (needs `CRYPTO_USER_API_*` and `KEY_DH_OPERATIONS`, added to
the fragment for the next build); for now wpa_supplicant@wlan0 +
systemd-networkd DHCP. pin mux: 2 never enumerated, 4 does.

## Hardware (from the Android live DT and `/sys/bus/sdio` under Android)

- Module: AICSemi **AIC8800D80**, SDIO vendor `0xc8a1`, device `0x0082` /
  `0x0182` (Android modules `aic8800_bsp`, `aic8800_fdrv`, `aic8800_btlpm`,
  `sunxi_rfkill`).
- Host: `sdmmc@4021000` (vendor `sdc1`), SPI 40, 4-bit, 3.3 V signalling
  (`sunxi-dis-signal-vol-sw`), `cap-sdio-irq`. Mainline node `mmc1`,
  compatible `allwinner,sun50i-a100-mmc`, clocks `CLK_BUS_MMC1`/`CLK_MMC1`.
- Pins: PG0-PG5 function `sdc1` = **mux 4** (not 2 as on A523/H616; found
  by trying 2..6 live: only 4 enumerated `mmc1:390b`), pull-up. Not muxed
  by U-Boot. Bank G runs at 1.8 V (`0x02000340` bit 6).
- `wlan_regon` = r_pio **PM1**, `wlan_hostwake` = PM0, `bt_rst_n` = PM4.
- PIO layout (measured): bank stride 0x30, cfg 4 bits/pin at +0x00, data
  +0x10, drive +0x14.., pull 2 bits/pin at +0x24.. (PF0-5 = 0x222222 = SD
  card confirms the layout; the PL0/PL1/PL10 pulls match the vendor DT).

## Software

- No H726 pinctrl/GPIO driver yet, so [tools/wifiup](../tools/wifiup) sets
  PG0-5 and PM1 through `devmem`, pulses WL_REG_ON, rebinds `4021000.mmc` so
  the non-removable card is scanned, then loads the driver.
- Driver: Radxa packaging of the AICSemi SDIO driver
  (github.com/radxa-pkg/aic8800, pinned `5562c25`), ported to 6.18 by
  [kernel/patches/aic8800-linux-6.18.patch](../kernel/patches/aic8800-linux-6.18.patch)
  (timer API renames, cfg80211 op signatures with radio_idx/link_id,
  MODULE_IMPORT_NS string, wakeup_source_register). Built as modules: the
  kernel now has `MODULES=y`, every defconfig `=m` is still built in.
  Firmware: that repository's `fw/aic8800D80`, loaded via
  `aic_fw_path=/lib/firmware/aic8800D80`.
- The USBCON initramfs carries modules, firmware and `wifiup`, runs it at
  boot (log `/tmp/wifiup.log`) and copies everything into Debian on
  switch_root: `/lib/modules/$(uname -r)/extra`, `/lib/firmware/aic8800D80`,
  `/usr/local/sbin/wifiup` and `busybox` (for devmem),
  `/root/initramfs-wifi.log`.
- Debian: `iw`, `iwd`, `wireless-regdb`; systemd-networkd DHCP on `wl*`.
  Connect with `iwctl station wlan0 connect <SSID>` (once iwd runs), or
  with wpa_supplicant:
  `wpa_passphrase <SSID> >> /etc/wpa_supplicant/wpa_supplicant-wlan0.conf`
  then `systemctl restart wpa_supplicant@wlan0`.
