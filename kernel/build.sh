#!/bin/bash
# Build the HY320F (H726) AArch64 mainline kernel: Image + DTB + modules.tar.
# Run on a Debian/Ubuntu x86_64 host or WSL2 distro with aarch64 cross-toolchain:
#   USBCON=1 ./kernel/build.sh
#
# Modes:
#   USBCON=1  Standard boot image (USB serial console if PC attached, otherwise
#             switches USB0 to host mode and boots Debian from USB/SD rootfs.img).
#   SMOKE=1   UART-less smoke-test variant -> out/smoke/ (waits 30 s, reboots).
set -euo pipefail
SMOKE=${SMOKE:-0}
# SCREEN=1: colour bands 10 s, on-screen summary 60 s, then reset -> out/screen/
SCREEN=${SCREEN:-0}
# FLIPTEST=1 (with USBCON=1): AFBD page-flip test at boot, colour bands -> out/fliptest/
# USBCON=1: shell over a USB CDC-ACM gadget, status on screen, host-mode rootfs boot -> out/usbcon/
USBCON=${USBCON:-0}
# The supervised SVP tools run from the SD root. USBCON also supplies the
# USB role handoff and find_root startup, not just the serial console.
if [ "${SVP:-0}" = 1 ]; then USBCON=1; fi

KVER=6.18.62
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-/build}"
mkdir -p "$WORK"
KDIR="$WORK/linux-$KVER"
OUT="$HERE/../out"
[ "$SMOKE" = 1 ] && OUT="$OUT/smoke"
[ "$SCREEN" = 1 ] && OUT="$OUT/screen"
[ "$USBCON" = 1 ] && OUT="$OUT/usbcon"
[ "${FLIPTEST:-}" = 1 ] && OUT="$HERE/../out/fliptest"
[ "${SVP:-0}" = 1 ] && OUT="$HERE/../out/svp"
if [ "${HDR_HISTOGRAM:-0}" = 1 ] && [ "${HDR_REFERENCE:-0}" != 1 ]; then
	echo "HDR_HISTOGRAM requires HDR_REFERENCE=1"; exit 1
fi
if [ "${HDR_REFERENCE:-0}" = 1 ]; then
	[ "${SVP:-0}" = 1 ] && [ -n "${BUILD_OUT:-}" ] || {
		echo "HDR_REFERENCE requires SVP=1 and a separate BUILD_OUT"; exit 1;
	}
	[[ "$BUILD_OUT" = /* ]] || { echo "HDR_REFERENCE needs an absolute POSIX BUILD_OUT"; exit 1; }
	hdr_out="$(realpath -m -- "$BUILD_OUT")"
	project_out="$(realpath -m -- "$HERE/../out")"
	case "$hdr_out/" in
		"$project_out/"|"$project_out/svp/"*|"$project_out/svp-next/"*|"$project_out/hdmi-mcu-test/"*)
			echo "HDR_REFERENCE cannot overwrite an existing stock/SDR/MCU bundle"; exit 1;;
	esac
	if [ "${HDR_HISTOGRAM:-0}" = 1 ] && [[ "$hdr_out/" = "$project_out/hdr-reference/"* ]]; then
		echo "HDR_HISTOGRAM needs a separate output from hdr-reference"; exit 1
	fi
	case "${hdr_out,,}/" in
		*/onedrive/*) echo "HDR_REFERENCE outputs must be outside OneDrive"; exit 1;;
	esac
	if [ "${HDMI_MCU:-0}${HDMI_MCU_TEST:-0}${SMOKE}${SCREEN}${FLIPTEST:-0}" != 00000 ]; then
		echo "HDR_REFERENCE must be separate from MCU/smoke/screen/flip tests"; exit 1
	fi
fi
OUT="${BUILD_OUT:-$OUT}"
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
# A neutral "user@host" in the kernel version string instead of the build
# PC's, so images for an install stick carry no personal names.
export KBUILD_BUILD_USER="${KBUILD_BUILD_USER:-hy320f}" KBUILD_BUILD_HOST="${KBUILD_BUILD_HOST:-build}"

cd "$WORK"
if [ ! -d "$KDIR" ]; then
	wget -q "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$KVER.tar.xz"
	wget -q -O sha256sums.asc https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc
	grep " linux-$KVER.tar.xz\$" sha256sums.asc | sha256sum -c
	tar xf "linux-$KVER.tar.xz"
fi

echo ">> busybox (static arm64, Debian package)"
if [ ! -x "$WORK/busybox/usr/bin/busybox" ]; then
	dpkg --print-foreign-architectures | grep -qx arm64 || dpkg --add-architecture arm64
	apt-get update -qq
	rm -rf "$WORK/bbdeb" && mkdir -p "$WORK/bbdeb" && cd "$WORK/bbdeb"
	apt-get download busybox-static:arm64
	dpkg-deb -x busybox-static_*_arm64.deb "$WORK/busybox"
	cd "$WORK"
fi
file "$WORK/busybox/usr/bin/busybox" | grep -q 'ARM aarch64.*statically linked'

tr -d '\r' < "$HERE/initramfs/init" > "$WORK/init"
cat > "$WORK/initramfs.list" <<EOF
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
dir /bin 0755 0 0
dir /proc 0755 0 0
dir /sys 0755 0 0
dir /tmp 1777 0 0
file /bin/busybox $WORK/busybox/usr/bin/busybox 0755 0 0
slink /bin/sh busybox 0777 0 0
file /init $WORK/init 0755 0 0
EOF
if [ "$SCREEN" = 1 ]; then
	python3 "$HERE/../tools/fb_pattern.py" "$WORK/pattern.raw"
	echo screen > "$WORK/screen"
	echo "dir /etc 0755 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/pattern.raw $WORK/pattern.raw 0644 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/screen $WORK/screen 0644 0 0" >> "$WORK/initramfs.list"
fi
if [ "${FLIPTEST:-}" = 1 ]; then
	# 1920x1080 XRGB8888: 360 lines white, 360 red, 360 blue (bytes B,G,R,X).
	python3 -c "import sys; sys.stdout.buffer.write(b'\xff'*4*1920*360 + b'\x00\x00\xff\x00'*1920*360 + b'\xff\x00\x00\x00'*1920*360)" > "$WORK/flip.raw"
	echo fliptest > "$WORK/fliptest"
	echo "dir /etc 0755 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/flip.raw $WORK/flip.raw 0644 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/fliptest $WORK/fliptest 0644 0 0" >> "$WORK/initramfs.list"
fi
if [ "$USBCON" = 1 ]; then
	echo usbcon > "$WORK/usbcon"
	echo "dir /etc 0755 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/usbcon $WORK/usbcon 0644 0 0" >> "$WORK/initramfs.list"
fi
if [ "$SMOKE" = 1 ]; then
	echo smoke > "$WORK/smoke"
	echo "dir /etc 0755 0 0" >> "$WORK/initramfs.list"
	echo "file /etc/smoke $WORK/smoke 0644 0 0" >> "$WORK/initramfs.list"
fi

echo ">> overlay H726 sources"
cd "$KDIR"
install -m644 "$HERE/drivers/clk/sunxi-ng/ccu-sun50i-h726.c" drivers/clk/sunxi-ng/
install -m644 "$HERE/include/dt-bindings/clock/sun50i-h726-ccu.h" include/dt-bindings/clock/
install -m644 "$HERE/include/dt-bindings/reset/sun50i-h726-ccu.h" include/dt-bindings/reset/
install -m644 "$HERE/dts/sun50i-h726-hy320f.dts" arch/arm64/boot/dts/allwinner/
if [ "${HDMI_MCU_TEST:-0}" = 1 ]; then
	[ "${HDMI_MCU:-0}" = 1 ] || { echo "HDMI_MCU_TEST requires HDMI_MCU=1"; exit 1; }
	python3 "$HERE/../tools/hdmi/enable-mcu-test-dts.py" arch/arm64/boot/dts/allwinner/sun50i-h726-hy320f.dts
fi
# NOEHCI0=1 (diagnostic): leave the USB0 host controller (EHCI0/OHCI0) disabled.
if [ "${NOEHCI0:-}" = 1 ]; then
	python3 - arch/arm64/boot/dts/allwinner/sun50i-h726-hy320f.dts <<'EOP'
import re, sys
p = sys.argv[1]; s = open(p).read()
for n in ("ehci0: usb@4101000", "ohci0: usb@4101400"):
    i = s.index(n); j = s.index('status = "okay";', i)
    s = s[:j] + 'status = "disabled";' + s[j + len('status = "okay";'):]
open(p, "w").write(s)
EOP
fi
grep -q CLK_SUN50I_H726 drivers/clk/sunxi-ng/Kconfig || cat >> drivers/clk/sunxi-ng/Kconfig <<'EOF'

config CLK_SUN50I_H726
	bool "Support for the Allwinner H726 main CCU (bring-up subset)"
	depends on SUNXI_CCU && (ARM64 || COMPILE_TEST)
	default ARCH_SUNXI
EOF
grep -q ccu-sun50i-h726.o drivers/clk/sunxi-ng/Makefile || \
	echo 'obj-$(CONFIG_CLK_SUN50I_H726) += ccu-sun50i-h726.o' >> drivers/clk/sunxi-ng/Makefile
# H726 main PIO pinctrl (0x02000000, banks PB..PH, DT pinmux table).
install -m644 "$HERE/drivers/pinctrl/sunxi/pinctrl-sun50i-h726.c" drivers/pinctrl/sunxi/
grep -q PINCTRL_SUN50I_H726 drivers/pinctrl/sunxi/Kconfig || cat >> drivers/pinctrl/sunxi/Kconfig <<'EOF'

config PINCTRL_SUN50I_H726
	bool "Support for the Allwinner H726 main PIO"
	default ARCH_SUNXI
	select PINCTRL_SUNXI
EOF
grep -q pinctrl-sun50i-h726.o drivers/pinctrl/sunxi/Makefile || \
	echo 'obj-$(CONFIG_PINCTRL_SUN50I_H726) += pinctrl-sun50i-h726.o' >> drivers/pinctrl/sunxi/Makefile
grep -q sun50i-h726-hy320f.dtb arch/arm64/boot/dts/allwinner/Makefile || \
	echo 'dtb-$(CONFIG_ARCH_SUNXI) += sun50i-h726-hy320f.dtb' >> arch/arm64/boot/dts/allwinner/Makefile
# H726 entry (GPU + VE domains) for the mainline A523 PCK-600 driver.
grep -q sun50i-h726-pck-600 drivers/pmdomain/sunxi/sun55i-pck600.c || 	patch -s -p1 < "$HERE/patches/linux-h726-pck600.patch"
# H726 display IOMMU: optional clock/reset, translate only attached masters.
grep -q sun50i-h726-iommu drivers/iommu/sun50i-iommu.c || \
	patch -s -p1 < "$HERE/patches/linux-sun50i-iommu-h726.patch"
# Trees patched before 2026-11-10 translate master 2 (display, which has no
# iommus and must stay in bypass); now only VE0/VE1 (masters 0/1) are.
sed -i 's/\.bypass_val = 0x7f & ~BIT(2),/.bypass_val = 0x7f \& ~(BIT(0) | BIT(1)),/' \
	drivers/iommu/sun50i-iommu.c
# Mainline Cedrus (V4L2 stateless decoder) for the H726 VE, see docs/ve3-regs.md.
grep -q sun50i-h726-video-engine drivers/staging/media/sunxi/cedrus/cedrus.c || \
	patch -s -p1 < "$HERE/patches/linux-cedrus-h726.patch"
# H726 display bypasses its IOMMU: exported decoder frames need physical
# contiguity for PRIME scanout, not just a contiguous VE device address.
grep -q CEDRUS_CAPABILITY_PHYS_CONTIGUOUS drivers/staging/media/sunxi/cedrus/cedrus.h || \
	patch -s -p1 < "$HERE/patches/linux-cedrus-h726-contig.patch"
# Keep CMA pressure opt-in; ordinary media sessions retain existing allocation.
grep -q "static bool cedrus_contiguous_capture" drivers/staging/media/sunxi/cedrus/cedrus_video.c || \
	patch -s -p1 < "$HERE/patches/linux-cedrus-h726-contig-optin.patch"
# Align untiled NV12 stride to 64 bytes so Mali-G31 (Panfrost) accepts linear DMA-BUFs at every width.
grep -q "bytesperline = ALIGN(width, 64);" drivers/staging/media/sunxi/cedrus/cedrus_video.c || \
	patch -s -p1 < "$HERE/patches/linux-cedrus-h726-stride64.patch"
# Cedar VE userspace shim (/dev/cedar_dev for libcedarc), ported from the
# Allwinner BSP by the orangepi-4a-mainline project (A523, same VE3).
mkdir -p drivers/media/platform/sunxi/cedar-ve
install -m644 "$HERE"/drivers/media/platform/sunxi/cedar-ve/* drivers/media/platform/sunxi/cedar-ve/
grep -q cedar-ve drivers/media/platform/sunxi/Kconfig || \
	sed -i '/^comment "Sunxi media platform drivers"/a source "drivers/media/platform/sunxi/cedar-ve/Kconfig"' \
		drivers/media/platform/sunxi/Kconfig
grep -q cedar-ve drivers/media/platform/sunxi/Makefile || \
	echo 'obj-y += cedar-ve/' >> drivers/media/platform/sunxi/Makefile
# Disabled-by-default HDMI observer and initialized-firmware MCU transport.
mkdir -p drivers/media/platform/sunxi/hdmirx
install -m644 "$HERE"/drivers/media/platform/sunxi/hdmirx/* drivers/media/platform/sunxi/hdmirx/
install -Dm644 "$HERE/include/uapi/linux/h726-hdmi-mcu.h" include/uapi/linux/h726-hdmi-mcu.h
grep -q sunxi/hdmirx/Kconfig drivers/media/platform/sunxi/Kconfig || \
	echo 'source "drivers/media/platform/sunxi/hdmirx/Kconfig"' >> drivers/media/platform/sunxi/Kconfig
grep -q 'hdmirx/' drivers/media/platform/sunxi/Makefile || \
	echo 'obj-y += hdmirx/' >> drivers/media/platform/sunxi/Makefile
# NSI interconnect master priorities (stock values; see the driver).
install -m644 "$HERE/drivers/soc/sunxi/sun50i-h726-nsi.c" drivers/soc/sunxi/
grep -q sun50i-h726-nsi.o drivers/soc/sunxi/Makefile || 	echo 'obj-$(CONFIG_ARCH_SUNXI) += sun50i-h726-nsi.o' >> drivers/soc/sunxi/Makefile
# Power off = RTC GPR2 flag + reset, so U-Boot standby wakes on key/IR.
install -m644 "$HERE/drivers/soc/sunxi/sun50i-h726-fake-poweroff.c" drivers/soc/sunxi/
grep -q sun50i-h726-fake-poweroff.o drivers/soc/sunxi/Makefile || \
	echo 'obj-$(CONFIG_ARCH_SUNXI) += sun50i-h726-fake-poweroff.o' >> drivers/soc/sunxi/Makefile
# KSC hardware keystone driver (/dev/hy320f-ksc, DMA-coherent LUT banks).
install -Dm644 "$HERE/include/uapi/linux/h726-ksc.h" include/uapi/linux/h726-ksc.h
install -m644 "$HERE/drivers/soc/sunxi/sun50i-h726-ksc.c" drivers/soc/sunxi/
grep -q sun50i-h726-ksc.o drivers/soc/sunxi/Makefile || \
	echo 'obj-$(CONFIG_ARCH_SUNXI) += sun50i-h726-ksc.o' >> drivers/soc/sunxi/Makefile
# H726 UART: CPR reads 0 -> give it FIFO size + auto RTS/CTS (Bluetooth UART1).
grep -q sun50i-h726-uart drivers/tty/serial/8250/8250_dw.c || \
	patch -s -p1 < "$HERE/patches/linux-8250-dw-h726-afce.patch"
grep -q PWM_SUN20I drivers/pwm/Kconfig || \
	patch -s -p1 < "$HERE/patches/linux-pwm-sun20i.patch"
grep -q "HY320F: no flow control" drivers/net/usb/ax88179_178a.c || \
	patch -s -p1 < "$HERE/patches/linux-ax88179-no-flowctl.patch"
grep -q sun50i-h726-codec sound/soc/sunxi/sun4i-codec.c || \
	patch -s -p1 < "$HERE/patches/linux-sun4i-codec-h726.patch"
grep -q SUN50I_H726_DAC_DPC_SRC_I2S sound/soc/sunxi/sun4i-codec.c || \
	patch -s -p1 < "$HERE/patches/linux-sun4i-codec-h726-i2s.patch"
grep -q sun4i_codec_platform_shutdown sound/soc/sunxi/sun4i-codec.c || \
	patch -s -p1 < "$HERE/patches/linux-sun4i-codec-h726-mute-shutdown.patch"
install -m644 "$HERE/drivers/sound/sun50i-h726-msp.c" sound/soc/sunxi/
grep -q SND_SUN50I_H726_MSP sound/soc/sunxi/Kconfig || cat >> sound/soc/sunxi/Kconfig <<'EOF'

config SND_SUN50I_H726_MSP
	tristate "Allwinner H726 MSP audio DSP"
	depends on SND && OF && (ARM64 && ARCH_SUNXI || COMPILE_TEST)
	select SND_PCM
	help
	  Trident/VS MSP audio DSP driver for Allwinner H726 HDMI-in audio
	  and the playback PCM that mixes app sound into it.
EOF
# trees prepared before the driver had its PCM
grep -A3 'config SND_SUN50I_H726_MSP' sound/soc/sunxi/Kconfig | grep -q 'select SND_PCM' || \
	sed -i '/^config SND_SUN50I_H726_MSP/,/help/ s/^\(\tdepends on SND .*\)$/\1\n\tselect SND_PCM/' sound/soc/sunxi/Kconfig
grep -q sun50i-h726-msp.o sound/soc/sunxi/Makefile || \
	echo 'obj-$(CONFIG_SND_SUN50I_H726_MSP) += sun50i-h726-msp.o' >> sound/soc/sunxi/Makefile
# H726 PRCM THS/GPADC clocks and mainline sun8i-thermal H726 sensor support.
grep -q CLK_BUS_R_THS include/dt-bindings/clock/sun55i-a523-r-ccu.h || \
	patch -s -p1 < "$HERE/patches/linux-sun55i-a523-r-ccu-h726-ths.patch"
grep -q sun50i-h726-ths drivers/thermal/sun8i_thermal.c || \
	patch -s -p1 < "$HERE/patches/linux-sun8i-thermal-h726.patch"
install -m644 "$HERE/drivers/media/rc/keymaps/rc-hy320f.c" drivers/media/rc/keymaps/
grep -q rc-hy320f.o drivers/media/rc/keymaps/Makefile || \
	echo 'obj-$(CONFIG_RC_MAP) += rc-hy320f.o' >> drivers/media/rc/keymaps/Makefile
python3 "$HERE/../tools/svp/gen_profile.py" --check
install -m644 "$HERE"/drivers/gpu/drm/tiny/h726-{afbd.c,svp.h,svp-sdr.h,svp-hdr-reference.h,hdr-hist.h} drivers/gpu/drm/tiny/
grep -q DRM_H726_AFBD drivers/gpu/drm/tiny/Kconfig || python3 - drivers/gpu/drm/tiny/Kconfig <<'EOP'
import sys
p = sys.argv[1]; s = open(p).read()
entry = """config DRM_H726_AFBD
	tristate "Allwinner H726 boot display (AFBD) takeover"
	depends on DRM && OF && (ARCH_SUNXI || COMPILE_TEST)
	select APERTURE_HELPERS
	select DRM_CLIENT_SELECTION
	select DRM_GEM_DMA_HELPER
	select DRM_KMS_HELPER
	help
	  KMS driver for the TV display path of the Allwinner H726 that the
	  boot loader has already set up (HY320F projector).

"""
i = s.index("config ")
open(p, "w").write(s[:i] + entry + s[i:])
EOP
grep -q h726-afbd.o drivers/gpu/drm/tiny/Makefile || 	echo 'obj-$(CONFIG_DRM_H726_AFBD) += h726-afbd.o' >> drivers/gpu/drm/tiny/Makefile

echo ">> config"
make -s defconfig
# Drop every SoC platform except Allwinner to keep the Image small.
for sym in $(grep -oE '^CONFIG_ARCH_[A-Z0-9_]+=y' .config | cut -d= -f1 | sed 's/^CONFIG_//'); do
	case "$sym" in
	ARCH_SUNXI|ARCH_*_SUPPORTS_*|ARCH_HAS_*|ARCH_WANT_*|ARCH_MMAP_*|ARCH_FORCE_*|ARCH_ENABLE_*|ARCH_INLINE_*|ARCH_KEEP_*|ARCH_HIBERNATION_*|ARCH_SUSPEND_*|ARCH_SPARSEMEM_*|ARCH_SELECT_*|ARCH_PROC_*|ARCH_FLATMEM_*|ARCH_MHP_*|ARCH_STACKWALK|ARCH_USE_*|ARCH_CORRECT_*|ARCH_DMA_*|ARCH_BINFMT_*|ARCH_SPLIT_*|ARCH_HAVE_*|ARCH_DEFAULT_*) ;;
	*) ./scripts/config --disable "$sym" ;;
	esac
done
# Trim defconfig families this board cannot use (the Image must end below
# 0x42000000 because MODULES=n builds every =m in). DRM drivers go too; the
# fragment re-enables DRM and our driver.
for sym in $(grep -oE '^CONFIG_(DRM_[A-Z0-9_]+|NET_VENDOR_[A-Z0-9_]+|WLAN_VENDOR_[A-Z0-9_]+|TOUCHSCREEN_[A-Z0-9_]+|SND_[A-Z0-9_]+|VIDEO_[A-Z0-9_]+)=[ym]' .config | cut -d= -f1 | sed 's/^CONFIG_//'); do
	./scripts/config --disable "$sym"
done
for sym in ETHERNET CAN NFC MTD ATA IIO XEN REMOTEPROC RPMSG FPGA INFINIBAND SCSI_UFSHCD 	USB_XHCI_HCD USB_DWC3 USB_DWC2 USB_CHIPIDEA USB_CDNS_SUPPORT USB_ISP1760 USB_RENESAS_USBHS 	MMC_DW MMC_SDHCI INPUT_TOUCHSCREEN NET_9P CEPH_FS NFS_FS CIFS; do
	./scripts/config --disable "$sym"
done
# MODULES=y (for the out-of-tree AIC8800 Wi-Fi driver) must not turn the
# defconfig =m drivers into modules nobody loads: build them in, as before.
sed -i 's/=m$/=y/' .config
scripts/kconfig/merge_config.sh -m .config "$HERE/config/hy320f.fragment" >/dev/null
# Plug-in hardware (controllers, USB audio/storage/network, webcams, ...)
# works as on a desktop distribution: every such driver as a module, loaded
# by udev when the device appears. Modules live in Debian, not the Image.
python3 "$HERE/config/hotplug.py" . .config "$HERE/config/hy320f.fragment" > "$WORK/hotplug.fragment"
scripts/kconfig/merge_config.sh -m .config "$WORK/hotplug.fragment" >/dev/null
# Experimental video plane is opt-in; the ordinary desktop build is unchanged.
if [ "${SVP:-0}" = 1 ]; then
	sed -i 's/^CONFIG_CMDLINE="\(.*\)"$/CONFIG_CMDLINE="\1 h726_afbd.video=1 sunxi_cedrus.contiguous_capture=1"/' .config
fi
if [ "${HDR_REFERENCE:-0}" = 1 ]; then
	sed -i 's/^CONFIG_CMDLINE="\(.*\)"$/CONFIG_CMDLINE="\1 h726_afbd.hdr_reference=1"/' .config
fi
if [ "${HDR_HISTOGRAM:-0}" = 1 ]; then
	sed -i 's/^CONFIG_CMDLINE="\(.*\)"$/CONFIG_CMDLINE="\1 h726_afbd.hdr_histogram=1"/' .config
fi
if [ "${HDMI_MCU:-0}" = 1 ]; then
	./scripts/config --module VIDEO_H726_HDMI_MCU
fi
if [ "${HDMI_MCU_TEST:-0}" = 1 ]; then
	sed -i 's/^CONFIG_CMDLINE="\(.*\)"$/CONFIG_CMDLINE="\1 h726_hdmi_mcu.allow_tx=1 h726_hdmi_mcu.allow_control=0"/' .config
fi
make -s olddefconfig
if [ "${HDMI_MCU:-0}" = 1 ]; then
	grep -qx CONFIG_VIDEO_H726_HDMI_MCU=m .config || exit 1
fi
# Whatever the board fragment builds in is still built in (a core that
# hotplug.py made a module would drag its dependents down to m). Symbols
# this kernel doesn't define at all are not in .config and don't count.
for want in $(grep -E '^CONFIG_[A-Z0-9_]+=y$' "$HERE/config/hy320f.fragment" | tr -d '\r'); do
	grep -qE "^(# )?${want%=y}[= ]" .config || continue
	grep -qx "$want" .config || { echo "board fragment lost: $want ($(grep -E "^(# )?${want%=y}[= ]" .config))"; exit 1; }
done
for want in CONFIG_VIDEO_H726_HDMIRX_OBSERVER=m CONFIG_VIDEO_H726_HDMI_MCU=m CONFIG_SQUASHFS=y CONFIG_OVERLAY_FS=y CONFIG_VIDEO_V4L2_SUBDEV_API=y CONFIG_VIDEO_SUNXI_CEDAR_VE=m CONFIG_VIDEO_SUNXI_CEDRUS=m CONFIG_DMABUF_HEAPS_SYSTEM=y CONFIG_DMABUF_HEAPS_CMA=y CONFIG_USB_MUSB_DUAL_ROLE=y CONFIG_USB_MUSB_SUNXI=y CONFIG_PHY_SUN4I_USB=y CONFIG_USB_CONFIGFS_ACM=y CONFIG_ARCH_SUNXI=y CONFIG_CLK_SUN50I_H726=y CONFIG_SERIAL_8250_DW=y CONFIG_CMDLINE_FORCE=y CONFIG_MMC_SUNXI=y CONFIG_DRM_H726_AFBD=y CONFIG_DRM_FBDEV_EMULATION=y CONFIG_FB_SIMPLE=y CONFIG_MODULES=y CONFIG_CFG80211=y CONFIG_MMC_SUNXI=y CONFIG_IR_SUNXI=y CONFIG_SUN55I_A523_R_CCU=y CONFIG_SUN55I_PCK600=y CONFIG_DRM_PANFROST=m CONFIG_RC_MAP=y CONFIG_BT_HCIUART_H4=y CONFIG_UHID=y CONFIG_ZRAM=y CONFIG_ZRAM_BACKEND_LZ4=y CONFIG_CRYPTO_USER_API_HASH=y CONFIG_SUN50I_IOMMU=y CONFIG_I2C_MV64XXX=y CONFIG_MFD_AXP20X_I2C=y CONFIG_REGULATOR_AXP20X=y CONFIG_PWM_SUN20I=y CONFIG_BACKLIGHT_PWM=y CONFIG_CPUFREQ_DT=y CONFIG_DEVFREQ_GOV_PERFORMANCE=y CONFIG_JOYSTICK_XPAD=m CONFIG_HID_PLAYSTATION=m CONFIG_SND_USB_AUDIO=m CONFIG_USB_VIDEO_CLASS=m CONFIG_SND_SUN4I_CODEC=m CONFIG_DMA_SUN6I=y CONFIG_PINCTRL_SUN50I_H726=y CONFIG_PINCTRL_SUN55I_A523_R=y CONFIG_UCLAMP_TASK=y CONFIG_NVMEM_SUNXI_SID=y CONFIG_SUN8I_THERMAL=y CONFIG_CPU_THERMAL=y; do
	grep -qx "$want" .config || { echo "config check failed: $want"; exit 1; }
done

echo ">> build"
make -s -j"$(nproc)" Image modules allwinner/sun50i-h726-hy320f.dtb

# AIC8800 Wi-Fi driver (out of tree, Radxa packaging of the AICSemi SDIO
# driver), built as modules against this tree -> $OUT/modules, firmware ->
# $OUT/firmware/aic8800D80 (installed into Debian, see tools/wifiup).
AIC_REV=5562c25
echo ">> aic8800 ($AIC_REV)"
[ -d "$WORK/aic8800" ] || git clone -q https://github.com/radxa-pkg/aic8800.git "$WORK/aic8800"
git -C "$WORK/aic8800" checkout -q -f "$AIC_REV"
git -C "$WORK/aic8800" clean -qfdx src/SDIO
# Port to 6.18: timer_*/timer_container_of, cfg80211 op signatures
# (radio_idx/link_id), MODULE_IMPORT_NS string, wakeup_source_register.
git -C "$WORK/aic8800" apply "$HERE/patches/aic8800-linux-6.18.patch"
# List the AKMs the firmware supports, so 802.11r networks get plain WPA2-PSK.
git -C "$WORK/aic8800" apply "$HERE/patches/aic8800-akm-suites.patch"
AICD="$WORK/aic8800/src/SDIO/driver_fw/driver/aic8800"
make -s -C "$KDIR" M="$AICD" CONFIG_AIC8800_BTLPM_SUPPORT=n modules
mkdir -p "$OUT/modules" "$OUT/firmware"
cp "$AICD"/aic8800_bsp/aic8800_bsp.ko "$AICD"/aic8800_fdrv/aic8800_fdrv.ko "$OUT/modules/"
"${CROSS_COMPILE}strip" --strip-debug "$OUT"/modules/*.ko
rm -rf "$OUT/firmware/aic8800D80"
cp -r "$WORK/aic8800/src/SDIO/driver_fw/fw/aic8800D80" "$OUT/firmware/"
install -m755 "$HERE/../tools/wifiup" "$OUT/wifiup"
# In-tree modules (Panfrost and what it pulls in) plus the AIC8800 ones in
# extra/, with modules.dep, as one /lib/modules/<release> tree.
KREL=$(cat include/config/kernel.release)
MODROOT="$WORK/modroot"
rm -rf "$MODROOT"
make -s INSTALL_MOD_PATH="$MODROOT" INSTALL_MOD_STRIP=1 modules_install
rm -f "$MODROOT/lib/modules/$KREL/build" "$MODROOT/lib/modules/$KREL/source"
mkdir -p "$MODROOT/lib/modules/$KREL/extra"
cp "$OUT"/modules/*.ko "$MODROOT/lib/modules/$KREL/extra/"
depmod -b "$MODROOT" "$KREL"
FULLROOT="$MODROOT"
# Boot subset for the initramfs: Wi-Fi, GPU, video and what they need.
BOOTROOT="$WORK/bootmodroot"
rm -rf "$BOOTROOT"
for m in aic8800_fdrv panfrost sunxi-cedrus sunxi-ve h726-hdmirx-observer h726-hdmi-mcu tcrypt; do
	# Not every build has every module (h726-hdmi-mcu needs HDMI_MCU=1).
	{ modprobe -d "$MODROOT" -S "$KREL" --show-depends "$m" 2>/dev/null || true; } |
		awk '$1 == "insmod" { print $2 }'
done | sort -u | while read -r ko; do
	mkdir -p "$BOOTROOT/$(dirname "${ko#$MODROOT/}")"
	cp "$ko" "$BOOTROOT/${ko#$MODROOT/}"
done
cp "$MODROOT/lib/modules/$KREL"/modules.order "$MODROOT/lib/modules/$KREL"/modules.builtin* "$BOOTROOT/lib/modules/$KREL/"
depmod -b "$BOOTROOT" "$KREL"
MODROOT="$BOOTROOT"
find "$MODROOT/lib/modules/$KREL" -name '*.ko' | sed "s|^$MODROOT||" | sort
# USBCON: put the Wi-Fi driver, firmware and wifiup into the initramfs too
# (init runs wifiup at boot and copies all of it into Debian), then relink.
if [ "$USBCON" = 1 ]; then
	{
		echo "dir /lib 0755 0 0"
		echo "dir /lib/modules 0755 0 0"
		( cd "$MODROOT" && find lib/modules/$KREL -mindepth 0 -type d | sort ) | 			while read -r d; do echo "dir /$d 0755 0 0"; done
		( cd "$MODROOT" && find lib/modules/$KREL -type f | sort ) | 			while read -r f; do echo "file /$f $MODROOT/$f 0644 0 0"; done
		echo "dir /lib/firmware 0755 0 0"
		echo "dir /lib/firmware/aic8800D80 0755 0 0"
		for f in "$OUT"/firmware/aic8800D80/*; do echo "file /lib/firmware/aic8800D80/${f##*/} $f 0644 0 0"; done
		echo "file /bin/wifiup $OUT/wifiup 0755 0 0"
		echo "file /bin/gpuup $HERE/../tools/gpuup 0755 0 0"
	} >> "$WORK/initramfs.list"
	make -s -j"$(nproc)" Image
	cp arch/arm64/boot/Image "$OUT/Image"
fi
# The full tree goes to Debian (tools/mkrootfs.sh, or untar on the device);
# the marker, the final Image's `uname -v` (the USBCON relink above counts
# the build up once more), tells the initramfs to leave it be.
sed -n 's/.*UTS_VERSION "\(.*\)"/\1/p' include/generated/utsversion.h > "$FULLROOT/lib/modules/$KREL/.hy320f-full"
[ -s "$FULLROOT/lib/modules/$KREL/.hy320f-full" ] || { echo "no UTS_VERSION"; exit 1; }
tar -C "$FULLROOT" --owner=0 --group=0 -cf "$OUT/modules.tar" lib/modules/$KREL
echo "$(find "$FULLROOT/lib/modules/$KREL" -name '*.ko' | wc -l) modules -> $OUT/modules.tar"

mkdir -p "$OUT"
cp arch/arm64/boot/Image "$OUT/Image"
cp arch/arm64/boot/dts/allwinner/sun50i-h726-hy320f.dtb "$OUT/"
cp .config "$OUT/config"
python3 - "$OUT/Image" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read(64)
text_offset, image_size, flags = struct.unpack_from('<QQQ', d, 8)
magic = d[56:60]
print(f"Image header: magic={magic!r} text_offset={text_offset:#x} image_size={image_size:#x} ({image_size/2**20:.1f} MiB) flags={flags:#x}")
assert magic == b'ARM\x64'
# U-Boot puts the kernel at 0x42000000 and the DTB at 0x44000000 (tools/pack.sh).
assert 0x42000000 + text_offset + image_size <= 0x44000000, "Image+BSS would overlap the DTB load address"
# The boot image blob at 0x40007000 must end below the kernel (bootm overlap check).
assert 0x40008000 + len(open(sys.argv[1], 'rb').read()) + 4096 <= 0x42000000, "Image too large for the boot blob gap"
PY
if [ "$USBCON" = 1 ]; then
	python3 "$HERE/../tools/hdr/check-initramfs.py" "$OUT/Image" --out "$OUT/initramfs-validation.json"
fi
ls -la "$OUT"
sha256sum "$OUT/Image" "$OUT/sun50i-h726-hy320f.dtb"
