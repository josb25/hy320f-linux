#!/bin/sh
# 1 s system monitor with a synced log, to see what preceded a hang.
# Usage: memmon.sh [seconds] -> /var/log/hy320f-mon.log
N=${1:-120}; L=/var/log/hy320f-mon.log; : > $L
for i in $(seq 1 $N); do
	m=$(awk '/MemAvailable|SwapFree|CmaFree/{printf "%s=%dM ",$1,$2/1024}' /proc/meminfo)
	v=$(vmstat 1 2 | tail -1 | awk '{printf "r=%s b=%s si=%s so=%s bi=%s wa=%s id=%s", $1,$2,$7,$8,$9,$16,$15}')
	p=$(for c in mpv kodi.bin kwin_wayland plasmashell; do pid=$(pidof $c | cut -d" " -f1); [ -n "$pid" ] && printf "%s:%s:%dM " $c "$(awk '{print $3}' /proc/$pid/stat)" $(($(awk '/VmRSS/{print $2}' /proc/$pid/status)/1024)); done)
	echo "$(date +%T) $m $v | $p" >> $L; sync $L
done
