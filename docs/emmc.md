# eMMC (read-only bring-up)

**State (2026-11-10): works on hardware, read-only.**

DT: `mmc@4022000`, compatible `allwinner,sun50i-a100-emmc` (IDMA 13-bit, shift
2, matching controller version 0x50530). SPI 41, 8-bit bus, `cap-mmc-highspeed`,
`max-frequency` 52 MHz, `no-sd`, `no-sdio`, and a fixed always-on 3.3 V `vmmc`.
There is no `pinctrl-0`, because U-Boot has already muxed the PC pins. There is
no `vqmmc`, so the bus never switches signalling voltage.

`/init` sets every `mmcblk*` device read-only before reading. Nothing is mounted.

## SCREEN run with eMMC (flashed 2026-11-10 01:06)

The screen summary, transcribed by the user from a photo (OCR errors fixed):

    mmc0: new high speed DDR MMC card at address 0001
    mmcblk0: mmc0:0001 DG4008 7.28 GiB
    mmcblk0: p1 ... p29
    mmcblk0boot0 / mmcblk0boot1: mmc0:0001 DG4008 4.00 MiB
    ro: mmcblk0=1 mmcblk0p1..p29=1 mmcblk0boot0=1 mmcblk0boot1=1
    29 partitions: bootloader_a bootloader_b env_a env_b boot_a boot_b
      vendor_boot_a vendor_boot_b init_boot_a init_boot_b dtbo_a dtbo_b
      vbmeta_a vbmeta_b vbmeta_system_a vbmeta_system_b vbmeta_vendor_a
      vbmeta_vendor_b super misc frp empty metadata treadahead private
      media_data Reserve0_a Reserve0_b userdata
    vbmeta_a 95acfbe0d977e15c93b1e97bacc2ad2b   (dump: identical)
    dtbo_a   b21d5644e1ef36befeaf15d42ce82db1   (dump: identical)

Both md5 values match the 2026-11-06 dumps, so mainline reads the eMMC
correctly: a 7.28 GiB DG4008 chip, the same 29-partition GPT that Android sees,
and every device read-only. The only warnings are the harmless `regulatory.db`
and `ipmi_si` probe messages.
