#!/bin/sh
# HDMI input -> panel bring-up (rxreplay + route). Writes logged to /root/hdmi-undo.txt.
cd /root/hdmi
[ -f /root/hdmi-undo.txt ] && mv /root/hdmi-undo.txt /root/hdmi-undo-$(date +%H%M%S)-prev.txt
K=$(pgrep -x kwin_wayland); [ -n "$K" ] && kill -STOP $K
# With kwin stopped, plasmashell restarts about every 40 s; powerdevil and
# kded also drive the DRM output. Pause them for the HDMI session.
timeout 20 systemctl --user -M tv@ stop plasma-plasmashell.service plasma-kded6.service 	plasma-powerdevil.service 2>/dev/null || true
cp -n /root/mcu-hpd.py . 2>/dev/null || true
set -e
for s in clocks rx link; do python3 rxreplay.py $s >/tmp/up-$s.log 2>&1; done
rmmod h726_hdmi_mcu 2>/dev/null || true
modprobe h726_hdmi_mcu allow_tx=1 allow_control=1; sleep 1
python3 mcu-hpd.py 1 high >/tmp/up-hpd.log
for i in 1 2 3 4 5 6 7 8 9 10; do sleep 1; python3 rxreplay.py lock 2>&1 | tail -1 | grep -q "LINK\[1\].5=1 PHY\[9ab\].2=1" && break; done
python3 rxreplay.py lock 2>&1 | tail -1
rm -f /run/hdmi-routed
# Route to the panel only with the capture running: a route set up without
# input left the panel black until a reboot (2026-11-16). Without a signal
# hdmi-watch captures and routes on the first stable 1920x1080 signal.
if python3 rxreplay.py cap >/tmp/up-cap.log 2>&1; then
	python3 watch.py route
else
	echo "no signal yet: hdmi-watch starts capture and route"
fi
systemctl stop hdmi-watch 2>/dev/null || true; systemctl reset-failed hdmi-watch 2>/dev/null || true
systemd-run --unit=hdmi-watch --collect -p WorkingDirectory=/root/hdmi python3 -u /root/hdmi/watch.py
echo up done
