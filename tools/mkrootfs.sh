#!/bin/bash
# Build a Debian arm64 root filesystem as an ext4 image file for the USB stick.
# Run as root on a Debian/Ubuntu x86_64 host or WSL2 distro (needs mmdebstrap,
# qemu-user-static, binfmt-support, gcc-aarch64-linux-gnu, e2fsprogs):
#
#   sudo VARIANT=rusttv ./tools/mkrootfs.sh
#
# Output: out/rootfs/rootfs.img (ext4, label hy320f-root). Copy it to
# <stick>/hy320f/rootfs.img on an exFAT USB drive or SD card. The initramfs
# loop-mounts it and switch_roots into it when booted without a PC.
#
# Optional environment variables:
#   VARIANT       base | rusttv (default: rusttv)
#   LAUNCHER_BIN  path to cross-built rusttv-launcher-linux (default: out/rusttv/rusttv-launcher-linux)
#   THEMES_DIR    path to RustTV themes/ directory to pre-install (optional)
#   MODTAR        path to kernel modules.tar (default: out/usbcon/modules.tar or out/modules.tar)
#   FFMPEG_DIR    path to Cedrus FFmpeg install dir (default: /build/ffmpeg/install/opt/hy320f-ffmpeg)
#   COBALT_DIR    staged Cobalt 25 tree, see tools/cobalt/stage.sh (default: /root/cobalt-work/stage/cobalt-25)
#   CLEAN         1 = image for the install-stick release (tools/mkrelease.py):
#                 no SSH key (SSH_PUBKEY=none) and no data from this unit
#                 (work/hdmi-ref stays out). Stick SSH keys come from the stick.
#   SSH_PUBKEY    path to SSH public key for root login (auto-detects ~/.ssh/id_ed25519.pub if unset;
#                 "none" installs no key, for a clean install-stick image)
#   LOCALE        default system locale (default: en_US.UTF-8)
#   TZ            default timezone under /usr/share/zoneinfo (default: UTC)
#   WIFI_COUNTRY  two-letter Wi-Fi regulatory domain (default: US)
#   EFFECTS       reduced | full (default: reduced)
#   KODI_PRIME    true | false (default: true)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/../out/rootfs}"
WORK="${WORK:-/tmp/hy320f-rootfs}"
# VARIANT=rusttv: labwc + RustTV launcher (recommended TV system), 6G exFAT image.
# VARIANT=tv: legacy Plasma Bigscreen on Debian forky, 6G image.
# VARIANT=base: minimal headless Debian trixie, 3G image (fits on FAT32).
VARIANT="${VARIANT:-rusttv}"
LOCALE="${LOCALE:-en_US.UTF-8}"
TZ="${TZ:-UTC}"
WIFI_COUNTRY="${WIFI_COUNTRY:-US}"
if [ "$VARIANT" = tv ] || [ "$VARIANT" = rusttv ]; then
	SUITE="${SUITE:-forky}"
	SIZE="${SIZE:-6G}"
else
	SUITE="${SUITE:-trixie}"
	SIZE="${SIZE:-3G}"       # must stay below 4 GiB for FAT32
fi
# SSH_PUBKEY=none: no key at all (a clean image for an install stick that
# carries no personal data, see tools/mkrelease.py).
[ "${CLEAN:-0}" = 1 ] && SSH_PUBKEY=none
if [ "${SSH_PUBKEY:-}" = none ]; then
	SSH_PUBKEY=""
elif [ -z "${SSH_PUBKEY:-}" ]; then
	for cand in "${SUDO_USER:+/home/$SUDO_USER/.ssh/id_ed25519.pub}" "$HOME/.ssh/id_ed25519.pub" "$HOME/.ssh/id_rsa.pub"; do
		if [ -n "$cand" ] && [ -f "$cand" ]; then
			SSH_PUBKEY="$cand"
			break
		fi
	done
fi

mkdir -p "$OUT"
if [ "${REUSE_ROOTFS:-0}" != 1 ] || [ ! -x "$WORK/sbin/init" ]; then
	rm -rf "$WORK"; mkdir -p "$WORK"
fi

PKGS=systemd,systemd-sysv,systemd-resolved,systemd-timesyncd,udev,dbus,tzdata
PKGS=$PKGS,openssh-server,iproute2,iputils-ping,ca-certificates,wget
PKGS=$PKGS,nano,less,procps,psmisc,usbutils,kmod,e2fsprogs,dosfstools,exfatprogs
PKGS=$PKGS,util-linux,bash-completion,apt-utils,ethtool
# Wi-Fi (AIC8800D80; driver + firmware are copied in by the initramfs)
PKGS=$PKGS,iw,iwd,wpasupplicant,wireless-regdb
# Board helpers: busybox for devmem, Bluetooth (bt-agent from bluez-tools), IR remote tools, zram swap
PKGS=$PKGS,busybox,bluez,ir-keytable,systemd-zram-generator,earlyoom,bluez-tools
if [ "$VARIANT" = tv ]; then
	PKGS=$PKGS,plasma-bigscreen,kwin-wayland,plasma-workspace,dbus-user-session
	PKGS=$PKGS,libgl1-mesa-dri,libegl-mesa0,breeze-icon-theme
	PKGS=$PKGS,fonts-noto-core,konsole,xdg-desktop-portal-kde,locales,network-manager
	# Bigscreen's Bluetooth KCM imports org.kde.bluezqt (not pulled in by Depends).
	PKGS=$PKGS,qml6-module-org-kde-bluezqt,bluedevil
	# On-screen keyboard (KWin input method, see kwinrc [Wayland] below)
	PKGS=$PKGS,plasma-keyboard
	# minbase installs no Recommends: without qt6-svg-plugins Qt cannot load SVG
	# icons and almost every Breeze icon in the UI is missing (2026-11-10).
	PKGS=$PKGS,qt6-svg-plugins,qt6-qpa-plugins,libkf6iconthemes-bin,kde-cli-tools
	# Media apps (software decode until the VE works)
	PKGS=$PKGS,kodi,mpv
	# PipeWire session manager: without it there is no sink at all and
	# Kodi stalls playback on the dead audio clock (dummy sink until sound).
	PKGS=$PKGS,wireplumber
fi
if [ "$VARIANT" = rusttv ]; then
	# labwc + RustTV (config/labwc, config/rusttv); wtype and grim drive and
	# screenshot it over SSH.
	PKGS=$PKGS,labwc,foot,grim,wtype,dbus-user-session,polkitd,locales
	PKGS=$PKGS,libgl1-mesa-dri,libegl-mesa0,fonts-noto-core,breeze-icon-theme
	# Qt apps on Wayland with icons (no Recommends in minbase).
	PKGS=$PKGS,qt6-wayland,qt6-svg-plugins
	PKGS=$PKGS,network-manager,wireplumber,pipewire-pulse,pipewire-alsa,xwayland
	# Bluetooth speakers and headphones (A2DP): WirePlumber's BlueZ monitor
	# needs PipeWire's BlueZ SPA plugin, otherwise pairing an audio device fails.
	PKGS=$PKGS,libspa-0.2-bluetooth
	# Apps (docs/backlog.md): players, phone link, files, browser, Flatpak, WebKit TV web apps.
	PKGS=$PKGS,kodi,mpv,vlc,kdeconnect,dolphin,falkon,flatpak,curl,xdg-desktop-portal,vainfo
	PKGS=$PKGS,libwebkitgtk-6.0-4,gstreamer1.0-plugins-bad,gstreamer1.0-gl,gstreamer1.0-libav
	# AirPlay receiver (RustTV Settings -> Screen Mirroring starts uxplay; Avahi advertises it).
	PKGS=$PKGS,uxplay,avahi-daemon,libnss-mdns,gstreamer1.0-pipewire,gstreamer1.0-alsa
	# Cobalt 25 loader_app (tools/cobalt) runtime libraries.
	PKGS=$PKGS,libwayland-egl1,libxkbcommon0,libasound2t64,libx11-6,libxcomposite1,libxrender1
fi

if [ "${REUSE_ROOTFS:-0}" = 1 ] && [ -x "$WORK/sbin/init" ]; then
	echo ">> reusing existing rootfs in $WORK (REUSE_ROOTFS=1)"
else
	# Optional reproducible mirror pinning: set DEBIAN_SNAPSHOT=20261203T000000Z
	# (or DEBIAN_MIRROR=...) so rolling Debian forky rebuilds stay deterministic.
	if [ -n "${DEBIAN_SNAPSHOT:-}" ]; then
		DEBIAN_MIRROR="https://snapshot.debian.org/archive/debian/${DEBIAN_SNAPSHOT}"
		MM_EXTRA=(--aptopt='Acquire::Check-Valid-Until "false"')
	else
		DEBIAN_MIRROR="${DEBIAN_MIRROR:-http://deb.debian.org/debian}"
		MM_EXTRA=()
	fi
	echo ">> mmdebstrap $SUITE arm64 ($DEBIAN_MIRROR)"
	mmdebstrap --arch=arm64 --variant=minbase --include="$PKGS" \
		"${MM_EXTRA[@]}" \
		--customize-hook='echo hy320f > "$1/etc/hostname"' \
		"$SUITE" "$WORK" "$DEBIAN_MIRROR"
fi

R="$WORK"
echo ">> configure"
printf '127.0.0.1\tlocalhost\n127.0.1.1\thy320f\n::1\tlocalhost ip6-localhost ip6-loopback\n' > $R/etc/hosts
# Root is mounted by the initramfs (loop image on the stick); nothing else.
: > $R/etc/fstab
echo 'LANG=C.UTF-8' > $R/etc/default/locale
if [ -f "$R/usr/share/zoneinfo/$TZ" ]; then
	ln -sf "/usr/share/zoneinfo/$TZ" $R/etc/localtime
	echo "$TZ" > $R/etc/timezone
fi
: > $R/etc/machine-id

mkdir -p $R/etc/systemd/network
cat > $R/etc/systemd/network/20-wired.network <<'EOF'
[Match]
Name=e*

[Network]
DHCP=yes
EOF
cat > $R/etc/systemd/network/30-wifi.network <<'EOF'
[Match]
Name=wl*

[Network]
DHCP=yes
EOF
ln -sf /run/systemd/resolve/stub-resolv.conf $R/etc/resolv.conf

# The screen console is shared with kernel messages (cmdline loglevel=8).
mkdir -p $R/etc/sysctl.d
echo 'kernel.printk = 4 4 1 7' > $R/etc/sysctl.d/10-console-loglevel.conf

# Keep the journal in RAM: the root image lives on a FAT stick. 8 MB: at 32 MB
# it was one of the larger idle users of the 919 MB (2026-11-22).
mkdir -p $R/etc/systemd/journald.conf.d
printf '[Journal]\nStorage=volatile\nRuntimeMaxUse=8M\n' > $R/etc/systemd/journald.conf.d/volatile.conf
# kded6 (Plasma's module daemon, pulled in with KDE Connect) idles at 12 MB
# and nothing here uses it: never let D-Bus start it. kiod6 and ksecretd stay
# startable on demand (KDE Connect transfers, Flatpak logins).
mkdir -p $R/usr/local/share/dbus-1/services
printf '[D-BUS Service]\nName=org.kde.kded6\nExec=/bin/false\n' \
	> $R/usr/local/share/dbus-1/services/org.kde.kded6.service

# Automatic root login on the screen (USB keyboard) and on the UART.
for g in getty@tty1 serial-getty@ttyS0; do
	mkdir -p $R/etc/systemd/system/$g.service.d
	cat > $R/etc/systemd/system/$g.service.d/autologin.conf <<EOF
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root --noclear %I \$TERM
EOF
done

# Board services: Wi-Fi (only if the initramfs did not already bring it up),
# Bluetooth (UART1 + btattach), zram swap.
install -m755 "$HERE/wifiup" "$HERE/btup" $R/usr/local/sbin/
cat > $R/etc/systemd/system/hy320f-wifi.service <<'UNIT'
[Unit]
Description=HY320F AIC8800 Wi-Fi bring-up
ConditionPathExists=!/sys/class/net/wlan0
Before=network-pre.target
Wants=network-pre.target

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/wifiup
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
UNIT
cat > $R/etc/systemd/system/hy320f-bt.service <<'UNIT'
[Unit]
Description=HY320F AIC8800 Bluetooth (UART1, H4)
After=hy320f-wifi.service
Before=bluetooth.service

[Service]
ExecStart=/usr/local/sbin/btup
Restart=on-failure
RestartSec=10

[Install]
WantedBy=multi-user.target
UNIT
printf '[zram0]\nzram-size = ram\ncompression-algorithm = lz4\n' > $R/etc/systemd/zram-generator.conf
# The AIC8800 driver defaults to debug+trace logging (~80 lines/s while
# streaming, journald at ~25 % CPU, dropped video frames). Set the module
# option for modprobe and a tmpfiles.d rule for the initramfs-loaded case.
mkdir -p $R/etc/modprobe.d $R/etc/tmpfiles.d
echo 'options aic8800_fdrv aicwf_dbg_level=3' > $R/etc/modprobe.d/hy320f-wifi.conf
echo 'w- /sys/module/aic8800_fdrv/parameters/aicwf_dbg_level - - - - 3' > $R/etc/tmpfiles.d/hy320f.conf
# Stock IR remote keymap (config/hy320f-ir.toml), loaded for sunxi-ir by udev.
install -D -m644 "$HERE/../config/hy320f-ir.toml" $R/etc/rc_keymaps/hy320f.toml
sed -i '1i sunxi-ir\t*\t/etc/rc_keymaps/hy320f.toml' $R/etc/rc_maps.cfg
# Stock BLE remote: key fixes for Bigscreen (pairing: docs/remote.md).
install -D -m644 "$HERE/../config/70-hy320f-bt-remote.hwdb" $R/etc/udev/hwdb.d/70-hy320f-bt-remote.hwdb
install -D -m644 "$HERE/../config/71-hy320f-ax88179.rules" $R/etc/udev/rules.d/71-hy320f-ax88179.rules
chroot $R systemd-hwdb update
# The remote's Power key must not power the box off (no way to switch it on).
# KillUserProcesses=yes (excluding root) ensures restarting hy320f-session
# tears down every child in tv's tty1 PAM session scope (e.g. uxplay).
mkdir -p $R/etc/systemd/logind.conf.d
printf '[Login]\nHandlePowerKey=ignore\nKillUserProcesses=yes\nKillExcludeUsers=root\n' > $R/etc/systemd/logind.conf.d/hy320f-power.conf
# Bluetooth remotes reconnect with latency 0, so keys work sooner after boot.
install -D -m644 "$HERE/../config/bluetooth.service.d/hy320f-connect-latency.conf" $R/etc/systemd/system/bluetooth.service.d/hy320f-connect-latency.conf
# Narrow BlueZ LE scan windows (96/16) so BLE scans don't starve 2.4 GHz Wi-Fi on AIC8800.
install -D -m644 "$HERE/../config/bluetooth/main.conf" $R/etc/bluetooth/main.conf
# Tune schedutil under Panfrost (20 ms rate limit, no RT min-clock boost on GPU IRQs).
install -m755 "$HERE/hy320f-cpufreq" $R/usr/local/sbin/
install -m644 "$HERE/../config/hy320f-cpufreq.service" $R/etc/systemd/system/
chroot $R systemctl enable hy320f-cpufreq >/dev/null 2>&1 || true
# The AIC8800 firmware is turned away by WPA2/WPA3 mesh routers when it
# offers protected management frames (status 53); without them it joins.
# (Its driver also hides FT and SAE, see kernel/patches/aic8800-akm-suites.patch.)
# Also disable Wi-Fi powersave + scan MAC randomization and retry forever.
install -D -m644 "$HERE/../config/NetworkManager/50-hy320f-wifi.conf" \
	$R/etc/NetworkManager/conf.d/hy320f-wifi.conf
# Memory guard + monitor: Plasma with GPU compositing can push the 1 GB box
# into swap thrash where even sshd stops answering. earlyoom kills the biggest
# client early; hy320f-mon logs memory/PSI/D-state tasks to /var/log (synced).
install -m755 "$HERE/hy320f-mon" $R/usr/local/sbin/
chroot $R systemctl disable earlyoom >/dev/null 2>&1 || true
cat > $R/etc/systemd/system/hy320f-earlyoom.service <<'UNIT'
[Unit]
Description=HY320F low-memory guard (earlyoom)
DefaultDependencies=no
After=local-fs.target

[Service]
# The launcher ranks, earlyoom kills. The launcher closes background apps
# first (linux.toml min_available_mib / max_swap_mib) and sets every app's
# oom_score_adj: 0 in front, 100 for a kept stream (Moonlight), 300/500/700
# for the others, the longest unused highest. earlyoom picks by oom_score,
# which includes that, so no --prefer list. Never the shell (labwc, RustTV),
# audio or sshd. 2026-11-22: -m 6 -s 10 let Moonlight, Warehouse and
# LocalSend thrash swap until the box froze; 2026-12-04: -m 15 (~140 of
# 918 MB) so it acts before the box crawls.
ExecStart=/usr/bin/earlyoom -r 0 -m 15 -s 40 -n --avoid '(^|/)(init|systemd.*|sshd|hy320f-mon|dbus-daemon|labwc|rusttv-.*|pipewire.*|wireplumber|Xwayland)$'
Nice=-15
OOMScoreAdjust=-1000
Restart=always

[Install]
WantedBy=multi-user.target
UNIT
cat > $R/etc/systemd/system/hy320f-mon.service <<'UNIT'
[Unit]
Description=HY320F memory/GPU monitor (log to SD)
DefaultDependencies=no
After=local-fs.target

[Service]
ExecStart=/usr/local/sbin/hy320f-mon
Nice=-15
OOMScoreAdjust=-1000
Restart=always

[Install]
WantedBy=multi-user.target
UNIT
mkdir -p $R/etc/systemd/system/ssh.service.d
printf '[Service]
OOMScoreAdjust=-900
Nice=-10
' > $R/etc/systemd/system/ssh.service.d/hy320f-prio.conf
echo 'kernel.hung_task_timeout_secs = 30' > $R/etc/sysctl.d/20-hy320f-hung.conf
# The root image is a file on exFAT: without direct I/O every block is cached
# twice (exFAT file + ext4), which halves the page cache on a 1 GB box.
cat > $R/etc/systemd/system/hy320f-loopdio.service <<'UNIT'
[Unit]
Description=HY320F root loop device: direct I/O (no double page cache)
DefaultDependencies=no
After=local-fs.target

[Service]
Type=oneshot
ExecStart=/usr/sbin/losetup --direct-io=on /dev/loop0

[Install]
WantedBy=multi-user.target
UNIT
# swappiness 100: idle anonymous memory goes to zram (lz4, ~8:1) before the
# code of running apps is dropped; every dropped code page is re-read from
# the slow USB SD reader. With 10, ARD (ATL + WebKit) re-read ~175 MB per
# 40 s and stalled 6.4 s on IO; with 100, 35 MB and 0.9 s (2026-12-04,
# MGLRU kernel). 150 without MGLRU let three apps sit in 700 MB of swap and
# app switches stall (2026-11-22); the launcher now closes background apps.
# page-cluster 0: zram has no seek cost, read-ahead of 8 pages only adds
# decompression work on every fault.
printf 'vm.swappiness = 100\nvm.vfs_cache_pressure = 50\nvm.page-cluster = 0\n' \
	> $R/etc/sysctl.d/30-hy320f-mem.conf
# VE: mainline Cedrus (V4L2, used by Kodi via FFmpeg and GStreamer v4l2sl*)
# is the default; the cedar shim for the vendor stack (libcedarc/gst-omx)
# shares its IRQ, so only one may be loaded:
# rmmod sunxi_cedrus; modprobe sunxi_ve (docs/ve3-regs.md).
mkdir -p $R/etc/modprobe.d
echo 'blacklist sunxi_ve' > $R/etc/modprobe.d/hy320f-cedrus.conf
# FFmpeg with the V4L2 request hwaccels (tools/ffmpeg/build.sh), for Kodi and
# Cobalt: same sonames as Debian's, picked up through their wrappers.
FFMPEG_DIR=${FFMPEG_DIR:-/build/ffmpeg/install/opt/hy320f-ffmpeg}
if [ -d "$FFMPEG_DIR/lib" ]; then
	# Guard against rolling Debian bumping libavcodec's SONAME past /opt/hy320f-ffmpeg.
	deb_avc=$(basename "$(ls $R/usr/lib/aarch64-linux-gnu/libavcodec.so.[0-9]* 2>/dev/null | head -1)" 2>/dev/null || true)
	deb_soname=$(echo "$deb_avc" | sed -E 's/^(libavcodec\.so\.[0-9]+).*/\1/')
	if [ -n "$deb_soname" ] && [ ! -e "$FFMPEG_DIR/lib/$deb_soname" ]; then
		echo "ERROR: Debian ships $deb_soname, but $FFMPEG_DIR/lib has $(ls "$FFMPEG_DIR/lib"/libavcodec.so.[0-9]* 2>/dev/null | xargs -r -n1 basename | tr '\n' ' ')— rebuild tools/ffmpeg/build.sh to match!" >&2
		exit 1
	fi
	mkdir -p $R/opt && cp -a "$FFMPEG_DIR" $R/opt/
	cat > $R/usr/local/bin/kodi <<'EOF'
#!/bin/sh
# Kodi on FFmpeg with the V4L2 request hwaccels (Cedrus), see
# tools/ffmpeg/ in hy320f-mainline. Same sonames as Debian FFmpeg.
[ -d /opt/hy320f-ffmpeg/lib ] &&
	export LD_LIBRARY_PATH=/opt/hy320f-ffmpeg/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
exec /usr/bin/kodi "$@"
EOF
	chmod 755 $R/usr/local/bin/kodi
	cat > $R/usr/local/bin/mpv <<'EOF'
#!/bin/sh
# Unmodified Debian mpv on FFmpeg with V4L2 request hwaccels (Cedrus), see
# tools/ffmpeg/ in hy320f-mainline. Same sonames as Debian FFmpeg.
[ -d /opt/hy320f-ffmpeg/lib ] &&
	export LD_LIBRARY_PATH=/opt/hy320f-ffmpeg/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
exec /usr/bin/mpv "$@"
EOF
	chmod 755 $R/usr/local/bin/mpv
else
	echo "note: $FFMPEG_DIR missing, Kodi decodes video in software"
fi
# Stateless V4L2-Request VA-API driver for Cedrus (H.264, HEVC, VP8, MPEG-2)
# with minimal deps so host apps and Flatpak runtimes dlopen it cleanly.
VAAPI_DRV="${VAAPI_DRV:-$HERE/../out/vaapi/v4l2_request_drv_video.so}"
if [ -f "$VAAPI_DRV" ]; then
	install -D -m755 "$VAAPI_DRV" "$R/opt/hy320f-vaapi/v4l2_request_drv_video.so"
	install -d "$R/usr/lib/aarch64-linux-gnu/dri"
	ln -sf /opt/hy320f-vaapi/v4l2_request_drv_video.so \
		"$R/usr/lib/aarch64-linux-gnu/dri/v4l2_request_drv_video.so"
fi
install -D -m644 "$HERE/../config/environment.d/60-hy320f-vaapi.conf" \
	"$R/etc/environment.d/60-hy320f-vaapi.conf"
install -D -m644 "$HERE/../config/profile.d/hy320f-vaapi.sh" \
	"$R/etc/profile.d/hy320f-vaapi.sh"
mkdir -p "$R/etc" && touch "$R/etc/environment"
grep -q '^LIBVA_DRIVERS_PATH=' "$R/etc/environment" || printf 'LIBVA_DRIVERS_PATH=/opt/hy320f-vaapi\n' >> "$R/etc/environment"
grep -q '^LIBVA_DRIVER_NAME=' "$R/etc/environment" || printf 'LIBVA_DRIVER_NAME=v4l2_request\n' >> "$R/etc/environment"
# Cobalt 25 (YouTube TV) with Cedrus decode via the FFmpeg above, native
# Wayland. Tree staged by tools/cobalt/stage.sh: loader_app, content/fonts and
# the extracted Evergreen content/app. rusttv-webapp runs it for youtube-tv.
COBALT_DIR=${COBALT_DIR:-/root/cobalt-work/stage/cobalt-25}
if [ -x "$COBALT_DIR/loader_app" ] && [ -f "$COBALT_DIR/content/app/cobalt/lib/libcobalt.so" ]; then
	mkdir -p $R/opt/cobalt-25 && cp -a "$COBALT_DIR/." $R/opt/cobalt-25/
	install -m755 "$HERE/cobalt/hy320f-youtube" $R/usr/local/bin/
else
	echo "note: $COBALT_DIR not staged, YouTube TV falls back to WebKit"
fi
mkdir -p $R/etc/wpa_supplicant
printf 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=netdev\nupdate_config=1\ncountry=%s\n' "$WIFI_COUNTRY" \
	> $R/etc/wpa_supplicant/wpa_supplicant-wlan0.conf
chmod 600 $R/etc/wpa_supplicant/wpa_supplicant-wlan0.conf
# Pairing agent: controllers and headsets pair without a PIN.
install -m644 "$HERE/../config/hy320f-bt-agent.service" $R/etc/systemd/system/
install -D -m755 "$HERE/hy320f-bt-autoconnect" $R/usr/local/sbin/hy320f-bt-autoconnect
install -m644 "$HERE/../config/hy320f-bt-autoconnect.service" $R/etc/systemd/system/
chroot $R systemctl enable hy320f-bt-autoconnect >/dev/null 2>&1 || true
# WirePlumber soft-mixer: prevents H726 internal codec mute DMA stall; the
# MSP DSP's playback PCM is the default speaker when it exists.
install -D -m644 "$HERE/../config/wireplumber/50-hy320f-soft-mixer.conf" \
	$R/etc/wireplumber/wireplumber.conf.d/50-hy320f-soft-mixer.conf
install -D -m644 "$HERE/../config/pipewire/50-hy320f-quantum.conf" \
	$R/etc/pipewire/pipewire.conf.d/50-hy320f-quantum.conf
# The codec DAC follows: I2S from the DSP with that PCM, else its own FIFO.
install -D -m755 "$HERE/hy320f-audio-route" $R/usr/local/sbin/hy320f-audio-route
install -m644 "$HERE/../config/hy320f-audio-route.service" $R/etc/systemd/system/
chroot $R systemctl enable hy320f-audio-route >/dev/null 2>&1 || true
# Every module of the kernel build (plug-in hardware: kernel/config/hotplug.py);
# the initramfs only carries what boot needs and leaves this tree alone.
if [ -z "${MODTAR:-}" ]; then
	if [ -f "$HERE/../out/usbcon/modules.tar" ]; then
		MODTAR="$HERE/../out/usbcon/modules.tar"
	else
		MODTAR="$HERE/../out/modules.tar"
	fi
fi
if [ -f "$MODTAR" ]; then
	tar -C $R -xf "$MODTAR"
else
	echo "note: $MODTAR missing, only the boot modules from the initramfs"
fi
for u in hy320f-wifi hy320f-bt hy320f-earlyoom hy320f-mon hy320f-loopdio bluetooth hy320f-bt-agent wpa_supplicant@wlan0; do
	chroot $R systemctl enable $u >/dev/null 2>&1 || true
done

TTY1_USER=root
if [ "$VARIANT" = tv ]; then
	# User "tv" (no password) is logged in on tty1 and starts the Bigscreen
	# Wayland session. No GPU driver yet: KWin composites with QPainter and
	# clients render with llvmpipe.
	chroot $R useradd -m -s /bin/bash -G video,render,input,audio,bluetooth,netdev tv
	chroot $R passwd -d tv >/dev/null
	sed -i -E 's/^# *(en_US.UTF-8|de_DE.UTF-8)/\1/' $R/etc/locale.gen
	chroot $R locale-gen >/dev/null
	printf 'LANG=%s\n' "$LOCALE" > $R/etc/default/locale
	SESS=$(ls $R/usr/share/wayland-sessions/*bigscreen*.desktop | head -1)
	EXEC=$(sed -n 's/^Exec=//p' "$SESS" | head -1)
	echo "Bigscreen session: ${SESS##*/}: $EXEC"
	{
		echo '# Start the TV interface on the first console (not over SSH).'
		echo 'if [ "$(tty)" = /dev/tty1 ] && [ -z "$WAYLAND_DISPLAY" ]; then'
		echo '	# Kodi mode (one-shot, set by hy320f-kodi-mode): Kodi alone on the'
		echo '	# display via GBM, no compositor and no Plasma in memory. Quitting'
		echo '	# Kodi (or Kodi failing to start) falls through to Plasma.'
		echo '	if [ -e /tmp/hy320f-kodi-mode ]; then'
		echo '		rm -f /tmp/hy320f-kodi-mode'
		echo '		/usr/lib/aarch64-linux-gnu/libexec/plasma-dbus-run-session-if-needed \'
		echo '			kodi --standalone --windowing=gbm > /tmp/kodi-gbm.log 2>&1'
		echo '	fi'
		echo '	# GPU (Panfrost, loaded by hy320f-gpu.service) -> OpenGL compositing;'
		echo '	# otherwise KWin composites on the CPU with QPainter.'
		echo '	[ -e /dev/dri/renderD128 ] || export KWIN_COMPOSE=Q'
		echo "	exec $EXEC > /tmp/bigscreen.log 2>&1"
		echo 'fi'
	} > $R/home/tv/.bash_profile
	chroot $R chown tv:tv /home/tv/.bash_profile
	# "Kodi (Vollbildmodus)": leave Plasma, run Kodi alone (~300 MB more
	# free memory than Kodi inside Plasma, where it got OOM-killed).
	cat > $R/usr/local/bin/hy320f-kodi-mode <<'EOF'
#!/bin/sh
# Leave Plasma and run Kodi alone on the display (GBM); quitting Kodi
# returns to Plasma. See ~tv/.bash_profile.
touch /tmp/hy320f-kodi-mode
qdbus6 org.kde.Shutdown /Shutdown org.kde.Shutdown.logout 2>/dev/null
# The logout call does not always end the session, and KWin alone is
# respawned by its wrapper: end the wrapper if Plasma is still up.
sleep 8
pgrep -u "$(id -u)" -x plasmashell >/dev/null &&
	pkill -TERM -u "$(id -u)" -f kwin_wayland_wrapper
EOF
	chmod 755 $R/usr/local/bin/hy320f-kodi-mode
	# Kodi: decode through the DRM PRIME decoder (-> V4L2 request, Cedrus).
	mkdir -p $R/home/tv/.kodi/userdata
	printf '<settings version="2">\n    <setting id="videoplayer.useprimedecoder">true</setting>\n</settings>\n' \
		> $R/home/tv/.kodi/userdata/guisettings.xml
	chroot $R chown -R tv:tv /home/tv/.kodi
	mkdir -p $R/usr/local/share/applications
	cat > $R/usr/local/share/applications/hy320f-kodi-mode.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=Kodi (Vollbildmodus)
Comment=Kodi ohne Plasma im Hintergrund, mehr Speicher für Videos
Exec=/usr/local/bin/hy320f-kodi-mode
Icon=kodi
Categories=AudioVideo;Video;Player;
EOF
	# Not needed in a Wayland TV session: X11 tray/menu proxies, session
	# restore, crash reporter (drkonqi) -> ~60 MB.
	mkdir -p $R/home/tv/.config/autostart $R/etc/systemd/user
	for a in gmenudbusmenuproxy xembedsniproxy org.kde.plasma-fallback-session-restore; do
		if [ -f $R/etc/xdg/autostart/$a.desktop ]; then { cat $R/etc/xdg/autostart/$a.desktop; echo Hidden=true; } > $R/home/tv/.config/autostart/$a.desktop; fi
	done
	# The single Mali-G31 core is the bottleneck at 1080p: no window
	# animations in KWin, half-length UI animations.
	printf '[KDE]\nAnimationDurationFactor=0.5\n' > $R/home/tv/.config/kdeglobals
	{
		echo '[Plugins]'
		for e in slide fadingpopups slidingpopups slidingnotifications maximize squash scale \
			windowaperture dimscreen frozenapp fullscreen blendchanges startupfeedback login \
			logout sessionquit dialogparent shakecursor; do echo "${e}Enabled=false"; done
		echo
		echo '[Wayland]'
		echo 'InputMethod=/usr/share/applications/org.kde.plasma.keyboard.desktop'
		echo 'VirtualKeyboardEnabled=true'
		# Mode 2: show on every text field. The default (1) shows it only
		# without an alphanumeric keyboard, and the BT remote reports a
		# full keyboard, so it never came up (KWin 6.7, D-Bus willShowOnActive).
		echo 'VirtualKeyboardMode=2'
		echo
		# No hot corners: the top-left one opened Overview, which shows
		# only black in the Bigscreen session (air-mouse users hit it).
		echo '[ElectricBorders]'
		for c in Top TopRight Right BottomRight Bottom BottomLeft Left TopLeft; do echo "$c=None"; done
		for e in overview windowview; do
			echo; echo "[Effect-$e]"; echo 'BorderActivate=9'; echo 'TouchBorderActivate=9'
		done
	} > $R/home/tv/.config/kwinrc
	# mpv's default scalers are too heavy for the Mali-G31: 1080p25 ran at
	# 8 fps, profile=fast plays it at full rate (2026-11-10).
	mkdir -p $R/home/tv/.config/mpv
	printf 'profile=fast\nhwdec=auto-safe\nvo=gpu\n' > $R/home/tv/.config/mpv/mpv.conf
	# Bluetooth file transfer and the MPRIS proxy are not used on the TV.
	mkdir -p $R/home/tv/.config/systemd/user
	for u in obex mpris-proxy; do ln -sf /dev/null $R/home/tv/.config/systemd/user/$u.service; done
	chroot $R chown -R tv:tv /home/tv/.config
	for u in plasma-gmenudbusmenuproxy.service plasma-xembedsniproxy.service \
		$(ls $R/usr/lib/systemd/user | grep -E '^drkonqi.*\.(service|socket|path|timer)$'); do
		ln -sf /dev/null $R/etc/systemd/user/$u
	done
	TTY1_USER=tv
	# Plasma's network UI (plasma-nm) drives NetworkManager: let it own
	# Ethernet and Wi-Fi (it runs wpa_supplicant itself) instead of networkd.
	for u in systemd-networkd systemd-networkd.socket wpa_supplicant@wlan0 iwd; do
		chroot $R systemctl disable $u >/dev/null 2>&1 || true
	done
	chroot $R systemctl enable NetworkManager >/dev/null 2>&1 || true
elif [ "$VARIANT" != rusttv ]; then
	chroot $R systemctl disable iwd >/dev/null 2>&1 || true
fi
if [ "$VARIANT" = rusttv ]; then
	# User "tv" (no password) runs the graphical Wayland session directly via
	# hy320f-session.service (PAMName=login, KillMode=control-group) on tty1,
	# replacing getty@tty1 + .bash_profile so restarts never leak children.
	chroot $R useradd -m -s /bin/bash -G video,render,input,audio,bluetooth,netdev tv
	chroot $R passwd -d tv >/dev/null
	sed -i -E 's/^# *(en_US.UTF-8|de_DE.UTF-8)/\1/' $R/etc/locale.gen
	chroot $R locale-gen >/dev/null
	printf 'LANG=%s\n' "$LOCALE" > $R/etc/default/locale
	install -m644 "$HERE/../config/hy320f-session.service" $R/etc/systemd/system/
	chroot $R systemctl disable getty@tty1 >/dev/null 2>&1 || true
	chroot $R systemctl enable hy320f-session >/dev/null 2>&1 || true
	# Remote keys (Home, power menu, volume) and full-screen windows.
	install -D -m644 "$HERE/../config/labwc/rc.xml" $R/home/tv/.config/labwc/rc.xml
	install -D -m644 "$HERE/../config/labwc/autostart" $R/home/tv/.config/labwc/autostart
	install -D -m644 "$HERE/../config/uxplay/uxplayrc" $R/home/tv/.config/uxplayrc
	# On-demand AirPlay viewer (unmodified mpv, socket-activated by UxPlay's tcpclientsink;
	# hy320f-airplay-wait holds the pre-opened TCP socket via MSG_PEEK until video arrives).
	install -d $R/usr/local/libexec
	aarch64-linux-gnu-gcc -O2 -Wall -Wextra -o $R/usr/local/libexec/hy320f-airplay-wait \
		"$HERE/hy320f-airplay-wait.c"
	install -D -m644 "$HERE/../config/uxplay/hy320f-airplay-view.socket" $R/etc/systemd/user/hy320f-airplay-view.socket
	install -D -m644 "$HERE/../config/uxplay/hy320f-airplay-view@.service" $R/etc/systemd/user/hy320f-airplay-view@.service
	mkdir -p $R/etc/systemd/user/sockets.target.wants
	ln -sf ../hy320f-airplay-view.socket $R/etc/systemd/user/sockets.target.wants/hy320f-airplay-view.socket
	# The launcher's limits and presets for this device (read at start, so
	# an image can be set up before its first boot).
	install -D -m644 "$HERE/../config/rusttv/linux.toml" $R/home/tv/.config/rusttv/linux.toml
	printf '720\n' > $R/home/tv/.config/rusttv/render-height
	# Settings → Effects before the first start: reduced (no shadows, no
	# backdrop) is ~15 % smoother on the Mali-G31. EFFECTS=full keeps them.
	if [ "${EFFECTS:-reduced}" = reduced ]; then
		install -D -m644 /dev/null $R/home/tv/.local/state/rusttv/effects-reduced
	fi
	LAUNCHER_BIN="${LAUNCHER_BIN:-$HERE/../out/rusttv/rusttv-launcher-linux}"
	if [ -f "$LAUNCHER_BIN" ]; then
		install -m755 "$LAUNCHER_BIN" $R/usr/local/bin/rusttv-launcher-linux
	else
		echo "note: $LAUNCHER_BIN missing: build via ./tools/build-rusttv.sh (or cross-build https://github.com/josb25/rusttv branch hy320f with --features linux,gpu-skia)"
	fi
	# Pre-install RustTV themes and Level 3 Pro skins if available.
	THEMES_DIR="${THEMES_DIR:-$(dirname "$LAUNCHER_BIN")/themes}"
	if [ -d "$THEMES_DIR" ]; then
		install -d $R/home/tv/.config/rusttv/themes
		cp -a "$THEMES_DIR"/. $R/home/tv/.config/rusttv/themes/
	fi
	# RustTV's RemoteDesktop portal (labwc has none): KDE Connect's phone
	# touchpad and keyboard. Same build as the launcher.
	PORTAL_BIN="$(dirname "$LAUNCHER_BIN")/rusttv-portal"
	if [ -f "$PORTAL_BIN" ]; then
		install -m755 "$PORTAL_BIN" $R/usr/local/bin/rusttv-portal
		install -D -m644 "$HERE/../config/portal/rusttv.portal" $R/usr/share/xdg-desktop-portal/portals/rusttv.portal
		install -D -m644 "$HERE/../config/portal/org.freedesktop.impl.portal.desktop.rusttv.service" $R/usr/share/dbus-1/services/org.freedesktop.impl.portal.desktop.rusttv.service
		install -D -m644 "$HERE/../config/portal/labwc-portals.conf" $R/etc/xdg/xdg-desktop-portal/labwc-portals.conf
	else
		echo "note: $PORTAL_BIN missing: cross-build with --bin rusttv-portal"
	fi
	# NetworkManager, Bluetooth, restart and power off for "tv" (without it
	# NetworkManager answers "Not authorized").
	install -D -m644 "$HERE/../config/50-hy320f-tv.rules" $R/etc/polkit-1/rules.d/50-hy320f-tv.rules
	# IR remote: every frame is a key press.
	install -m755 "$HERE/hy320f-irkeys" $R/usr/local/sbin/
	install -m644 "$HERE/../config/hy320f-irkeys.service" $R/etc/systemd/system/
	chroot $R systemctl enable hy320f-irkeys >/dev/null 2>&1 || true
	# Bluetooth remotes: Home held opens the launcher's overlay, as on IR.
	install -m755 "$HERE/hy320f-homekey" $R/usr/local/sbin/
	install -m644 "$HERE/../config/hy320f-homekey.service" $R/etc/systemd/system/
	chroot $R systemctl enable hy320f-homekey >/dev/null 2>&1 || true
	# Lens focus: a daemon drives the stepper; labwc's focus keys and the
	# launcher send it commands (`hy320f-focus up|down`); the focus keys go
	# through the launcher (`--control projector/focus`) for the pattern.
	aarch64-linux-gnu-gcc -O2 -Wall -o $R/usr/local/bin/hy320f-focus "$HERE/hy320f-focus.c"
	install -m644 "$HERE/../config/hy320f-focus.service" $R/etc/systemd/system/
	chroot $R systemctl enable hy320f-focus >/dev/null 2>&1 || true
	# ...and the launcher shows it as Settings → Projector → Focus and in the
	# side menu over apps, with a test pattern while it moves.
	install -d $R/etc/rusttv/device.d
	install -m644 "$HERE/../config/rusttv/hy320f-device.toml" $R/etc/rusttv/device.d/hy320f.toml
	# The HDMI input behind the device file's [[input]]: its viewer (mpv),
	# watched for a signal by the launcher.
	install -m755 "$HERE/hy320f-hdmi" "$HERE/hy320f-system" $R/usr/local/bin/
	install -d $R/usr/local/share/applications
	install -m644 "$HERE/../config/applications/hy320f-hdmi.desktop" $R/usr/local/share/applications/
	# ...and its receiver: a root service keeps it up, writes its status
	# and routes the picture to the panel while the viewer runs
	# (tools/hdmi/hdmid.py).
	install -d $R/usr/local/lib/hy320f-hdmi
	install -m644 "$HERE/hdmi/rxreplay.py" "$HERE/hdmi/watch.py" "$HERE/hdmi/route.py" \
		"$HERE/hdmi/mcu-hpd.py" "$HERE/hdmi/mcu-edid.py" "$HERE/hdmi/protocol.py" \
		"$HERE/hdmi/rxaud-on.py" \
		"$HERE/svp/ma-addr.txt" "$HERE/svp/ma-regs.txt" \
		$R/usr/local/lib/hy320f-hdmi/
	install -m755 "$HERE/hdmi/hdmid.py" $R/usr/local/lib/hy320f-hdmi/
	# Fast native Wayland HDMI viewer (~20 ms cold startup, replaces mpv --vo=wlshm).
	XDG_XML=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
	VP_XML=/usr/share/wayland-protocols/stable/viewporter/viewporter.xml
	if command -v wayland-scanner >/dev/null 2>&1 && [ -f "$XDG_XML" ] && [ -f "$VP_XML" ]; then
		hvw=$(mktemp -d)
		wayland-scanner client-header "$XDG_XML" "$hvw/xdg-shell-client-protocol.h"
		wayland-scanner private-code  "$XDG_XML" "$hvw/xdg-shell-client-protocol.c"
		wayland-scanner client-header "$VP_XML"  "$hvw/viewporter-client-protocol.h"
		wayland-scanner private-code  "$VP_XML"  "$hvw/viewporter-client-protocol.c"
		aarch64-linux-gnu-gcc -O2 -Wall -Wextra -I"$hvw" \
			-L"$R/usr/lib/aarch64-linux-gnu" \
			-o $R/usr/local/lib/hy320f-hdmi/hdmi-view \
			"$HERE/hdmi/hdmi-view.c" \
			"$hvw/xdg-shell-client-protocol.c" \
			"$hvw/viewporter-client-protocol.c" \
			-l:libwayland-client.so.0
		rm -rf "$hvw"
	else
		echo "note: wayland-scanner or wayland-protocols missing; skipping native hdmi-view build"
	fi
	install -m644 "$HERE/../config/hy320f-hdmi.service" $R/etc/systemd/system/
	chroot $R systemctl enable hy320f-hdmi >/dev/null 2>&1 || true
	# The stock register snapshots it replays are private: work/hdmi-ref
	# (a copy of the device's /root/hdmi-ref), root-only. Without them the
	# service doesn't start and the input shows "not available".
	install -d -m755 $R/var/lib/hy320f
	if [ "${CLEAN:-0}" != 1 ] && [ -d "$HERE/../work/hdmi-ref/hdmi-locked" ]; then
		install -d -m700 $R/var/lib/hy320f/hdmi-ref
		cp -a "$HERE/../work/hdmi-ref/." $R/var/lib/hy320f/hdmi-ref/
	fi
	# First-class 10-foot TV web apps (WebKitGTK 6.0 + GStreamer Cedrus HW decode + Flathub .flatpakref hook).
	install -m755 "$HERE/webapp/rusttv-webapp" $R/usr/local/bin/
	install -d $R/usr/local/lib/rusttv-webapp
	if PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig pkg-config --exists webkitgtk-6.0 gtk4 2>/dev/null && command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
		aarch64-linux-gnu-gcc -O2 -Wall \
			-o $R/usr/local/lib/rusttv-webapp/webkit-webapp-view \
			"$HERE/webapp/webkit-webapp-view.c" \
			$(PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig pkg-config --cflags --libs webkitgtk-6.0 gtk4)
	elif [ -x "$HERE/../out/webapp/webkit-webapp-view" ]; then
		install -m755 "$HERE/../out/webapp/webkit-webapp-view" $R/usr/local/lib/rusttv-webapp/
	else
		echo "note: libwebkitgtk-6.0-dev:arm64 missing; skipping webkit-webapp-view build"
	fi
	if [ -d /usr/include/aarch64-linux-gnu/qt6/QtWebEngineWidgets ] && command -v aarch64-linux-gnu-g++ >/dev/null 2>&1; then
		aarch64-linux-gnu-g++ -O2 -Wall -Wextra -fPIC -std=c++17 \
			-I/usr/include/aarch64-linux-gnu/qt6 \
			-I/usr/include/aarch64-linux-gnu/qt6/QtCore \
			-I/usr/include/aarch64-linux-gnu/qt6/QtGui \
			-I/usr/include/aarch64-linux-gnu/qt6/QtWidgets \
			-I/usr/include/aarch64-linux-gnu/qt6/QtWebEngineCore \
			-I/usr/include/aarch64-linux-gnu/qt6/QtWebEngineWidgets \
			-o $R/usr/local/lib/rusttv-webapp/rusttv-webapp-view \
			"$HERE/webapp/rusttv-webapp-view.cpp" \
			-L/usr/lib/aarch64-linux-gnu \
			-lQt6WebEngineWidgets -lQt6WebEngineCore -lQt6Widgets -lQt6Gui -lQt6Core
	elif [ -x "$HERE/../out/webapp/rusttv-webapp-view" ]; then
		install -m755 "$HERE/../out/webapp/rusttv-webapp-view" $R/usr/local/lib/rusttv-webapp/
	else
		echo "note: qt6-webengine-dev:arm64 missing; skipping rusttv-webapp-view build"
	fi
	HOME=$R/home/tv python3 "$HERE/webapp/rusttv-webapp" install youtube-tv >/dev/null 2>&1 || true
	# App store: the native Flathub store (C:\Tech\flathub-store, built with
	# its scripts/cross-aarch64.sh) replaces the flathub.org web app, which
	# is too slow in WebKit on 1 GB. The web app stays as the fallback.
	STORE_BIN="${STORE_BIN:-$HERE/../out/flathub-store/flathub-store}"
	STORE_SRC="${STORE_SRC:-$HERE/../../flathub-store}"
	if [ -f "$STORE_BIN" ] && [ -f "$STORE_SRC/packaging/install.sh" ]; then
		DESTDIR=$R PREFIX=/usr/local sh "$STORE_SRC/packaging/install.sh" "$STORE_BIN"
		sed -i 's|^Exec=flathub-store$|Exec=flathub-store --fullscreen|' \
			"$R/usr/local/share/applications/io.github.josb25.FlathubStore.desktop"
	else
		echo "note: $STORE_BIN missing: using the Flathub web app (build flathub-store with scripts/cross-aarch64.sh)"
		HOME=$R/home/tv python3 "$HERE/webapp/rusttv-webapp" install flathub >/dev/null 2>&1 || true
	fi
	# Keystone: Settings → Projector → Keystone stores the corners (as tv);
	# hy320f-keystone.service (root) loads them into the KSC at boot and
	# on every change (tools/ksc/hy320f-keystone.c, docs/keystone.md).
	aarch64-linux-gnu-gcc -O2 -Wall -o $R/usr/local/bin/hy320f-keystone \
		"$HERE/ksc/hy320f-keystone.c" "$HERE/ksc/ksc-lut.c" -lm
	install -d -m755 $R/var/lib/hy320f/keystone
	chroot $R chown tv:tv /var/lib/hy320f/keystone
	install -m644 "$HERE/../config/hy320f-keystone.service" $R/etc/systemd/system/
	chroot $R systemctl enable hy320f-keystone >/dev/null 2>&1 || true
	# Dual boot without a PC: Linux keeps slot b bootable once it is up, and
	# the launcher's Power panel restarts into Android (slot a); Android's
	# "Linux" app switches back (android/linux-switch).
	install -m755 "$HERE/hy320f-bootslot" $R/usr/local/sbin/
	for u in hy320f-boot-ok.service hy320f-boot-ok.timer hy320f-to-android.service; do
		install -m644 "$HERE/../config/$u" $R/etc/systemd/system/
	done
	chroot $R systemctl enable hy320f-boot-ok.timer >/dev/null 2>&1 || true
	# Install from a stick (tools/mkstick.py, docs/stick-install.md): the first
	# boot disables U-Boot's install script, backs up the stock firmware to the
	# stick and clones vbmeta/dtbo/bootloader from slot a to slot b. A second
	# unit lets the stick's own SSH key (made by mkstick.py) log in as root.
	for t in hy320f-stick-firstboot hy320f-stick-sshkey; do
		install -m755 "$HERE/$t" $R/usr/local/sbin/
		install -m644 "$HERE/../config/$t.service" $R/etc/systemd/system/
		chroot $R systemctl enable $t >/dev/null 2>&1 || true
	done
	install -D -m644 "$HERE/../config/rusttv/other-os.toml" $R/etc/rusttv/other-os.toml
	# Kodi: DRM PRIME decoder (Cedrus) for H.264 and HEVC, 8 and 10 bit
	# (10-bit comes out as 8-bit NV12, docs/ve.md). KODI_PRIME=false decodes
	# everything in software.
	mkdir -p $R/home/tv/.kodi/userdata
	printf '<settings version="2">\n    <setting id="videoplayer.useprimedecoder">%s</setting>\n</settings>\n' \
		"${KODI_PRIME:-true}" > $R/home/tv/.kodi/userdata/guisettings.xml
	mkdir -p $R/home/tv/.config/mpv
	printf 'profile=fast\nhwdec=auto-safe\nvo=gpu\n' > $R/home/tv/.config/mpv/mpv.conf
	# Global Flatpak override: Panfrost gradient workaround + Cedrus VA-API.
	install -D -m644 "$HERE/../config/flatpak/global" \
		"$R/home/tv/.local/share/flatpak/overrides/global"
	# Hardware decoders (Cedar, DMA heaps) for the video group.
	install -m644 "$HERE/../config/72-hy320f-cedar.rules" $R/etc/udev/rules.d/
	chroot $R chown -R tv:tv /home/tv
	TTY1_USER=tv
	for u in systemd-networkd systemd-networkd.socket wpa_supplicant@wlan0 iwd; do
		chroot $R systemctl disable $u >/dev/null 2>&1 || true
	done
	chroot $R systemctl enable NetworkManager >/dev/null 2>&1 || true
fi
sed -i "s/--autologin root/--autologin $TTY1_USER/" \
	$R/etc/systemd/system/getty@tty1.service.d/autologin.conf

if [ -n "${SSH_PUBKEY:-}" ] && [ -f "$SSH_PUBKEY" ]; then
	install -d -m700 $R/root/.ssh
	install -m600 "$SSH_PUBKEY" $R/root/.ssh/authorized_keys
else
	echo "note: SSH_PUBKEY not found; root SSH authorized_keys not installed (pass SSH_PUBKEY=/path/to/id_ed25519.pub)"
fi

cat > $R/etc/motd <<'EOF'

HY320F mainline arm64 - Debian, running from the stick (hy320f/ on it).
The stick itself is mounted at /media/stick. Android (slot a) is not touched.
EOF

NETD=systemd-networkd
[ "$VARIANT" = tv ] || [ "$VARIANT" = rusttv ] && NETD=   # NetworkManager instead (see above)
for u in $NETD systemd-resolved systemd-timesyncd ssh; do
	chroot $R systemctl enable $u >/dev/null 2>&1 || true
done
# Host keys are generated on first boot instead of being baked in.
rm -f $R/etc/ssh/ssh_host_*
mkdir -p $R/etc/systemd/system/ssh.service.d
cat > $R/etc/systemd/system/ssh.service.d/hostkeys.conf <<'EOF'
[Service]
# Reset first: Debian's own "sshd -t" check fails while host keys are missing.
ExecStartPre=
ExecStartPre=/usr/bin/ssh-keygen -A
ExecStartPre=/usr/sbin/sshd -t
EOF
chroot $R apt-get clean
rm -rf $R/var/lib/apt/lists/*

if [ "${IMMUTABLE:-0}" = 1 ]; then
	bash "$HERE/mkimmutable.sh" "$R" "$OUT"
else
	echo ">> ext4 image ($SIZE)"
	rm -f "$OUT/rootfs.img"
	# No lazy init: the image is a file on FAT, and loop-on-FAT cannot do the
	# WRITE_ZEROES that ext4lazyinit issues at runtime (it logs I/O errors).
	mke2fs -q -t ext4 -L hy320f-root -E lazy_itable_init=0,lazy_journal_init=0 \
		-d "$R" "$OUT/rootfs.img" "$SIZE"
	du -sh "$R" | sed 's/^/rootfs content: /'
	ls -l "$OUT/rootfs.img"
	sha256sum "$OUT/rootfs.img"
fi
