#!/bin/sh
# HY320F desktop benchmark: waits for the boot to settle, then measures
# boot time, memory/swap/CMA, pressure (PSI), idle CPU, KWin renderer,
# storage speed and GPU use. Usage: perfbench.sh [label]  -> /root/bench-<label>.txt
L=${1:-run}; OUT=/root/bench-$L.txt; exec > "$OUT" 2>&1
U=$(id -u tv); RT=/run/user/$U
asuser() { runuser -u tv -- env XDG_RUNTIME_DIR=$RT DBUS_SESSION_BUS_ADDRESS=unix:path=$RT/bus "$@"; }
# settle: session (plasmashell) up >= 180 s and 1-min load < 0.8, at most
# 8 min of session time.
while :; do e=$(ps -o etimes= -C plasmashell | head -1); e=${e:-0}; l=$(cut -d' ' -f1 /proc/loadavg)
  [ "$e" -gt 480 ] && break; [ "$e" -gt 180 ] && awk "BEGIN{exit !($l<0.8)}" && break; sleep 10; done
echo "== $L  $(date)  uptime $(cut -d' ' -f1 /proc/uptime)s  load $(cat /proc/loadavg)"
uname -v
echo "== boot"; systemd-analyze 2>/dev/null | head -2
systemd-analyze blame 2>/dev/null | head -15
echo "plasmashell start: $(ps -o etimes= -C plasmashell) s ago; kwin: $(ps -o etimes= -C kwin_wayland) s ago"
echo "== memory"; grep -E "MemTotal|MemAvailable|^Cached|SwapTotal|SwapFree|CmaTotal|CmaFree|Shmem:" /proc/meminfo
cat /sys/block/zram0/mm_stat 2>/dev/null | awk '{printf "zram: orig %d MB, compr %d MB, used %d MB\n",$1/1048576,$2/1048576,$3/1048576}'
echo "== top PSS (MB) / swap (MB)"
for p in /proc/[0-9]*; do r=$p/smaps_rollup; [ -r $r ] || continue
  awk 2>/dev/null -v c="$(cat $p/comm 2>/dev/null)" '/^Pss:/{p=$2}/^Swap:/{s=$2}END{if(p+s>4000)printf "%7.1f %7.1f %s\n",p/1024,s/1024,c}' $r 2>/dev/null; done | sort -rn | head -22
echo "procs: $(ls -d /proc/[0-9]* | wc -l)  user services: $(asuser systemctl --user list-units --type=service --state=running --no-legend 2>/dev/null | wc -l)"
echo "== PSI"; for f in cpu memory io; do echo "$f: $(head -2 /proc/pressure/$f | tr '\n' ' ')"; done
echo "== idle CPU (20 s)"
s1=$(head -1 /proc/stat); for p in /proc/[0-9]*; do echo "$(cat $p/comm 2>/dev/null) $(awk '{print $14+$15}' $p/stat 2>/dev/null)"; done > /tmp/b1; sleep 20
s2=$(head -1 /proc/stat); for p in /proc/[0-9]*; do echo "$(cat $p/comm 2>/dev/null) $(awk '{print $14+$15}' $p/stat 2>/dev/null)"; done > /tmp/b2
echo "$s1
$s2" | awk '{t=0;for(i=2;i<=NF;i++)t+=$i; T[NR]=t; I[NR]=$5+$6} END{printf "total busy %.1f%% of 4 cores\n",100*(1-(I[2]-I[1])/(T[2]-T[1]))}'
awk 'NR==FNR{a[$1]+=$2;next}{b[$1]+=$2}END{for(k in b)if(b[k]-a[k]>10)printf "  %5.1f%% %s\n",(b[k]-a[k])/20,k}' /tmp/b1 /tmp/b2 | sort -rn | head -8
echo "cpufreq time_in_state:"; cat /sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state | tr '\n' ' '; echo
echo "== KWin"
asuser qdbus6 org.kde.KWin /KWin supportInformation 2>/dev/null | grep -iE "^Compositing|OpenGL (vendor|renderer|version)|Platform|^Animation|Software|Graphics|llvmpipe|qpainter|Qt Quick|Color|refresh|Direct scanout|Triple|Latency|Effects:" | head -20
asuser qdbus6 org.kde.KWin /KWin supportInformation 2>/dev/null | sed -n '/^Loaded Effects/,/^$/p' | head -30
echo "== GPU (panfrost fdinfo, kwin+plasmashell, 10 s)"
for c in kwin_wayland plasmashell; do pid=$(pidof $c | cut -d' ' -f1); [ -n "$pid" ] || continue
  g() { cat /proc/$pid/fdinfo/* 2>/dev/null | awk '/drm-engine-/{s+=$2}END{print s+0}'; }
  a=$(g); sleep 10; b=$(g); echo "$c gpu busy $(( (b-a)/100000000 ))%  mem: $(cat /proc/$pid/fdinfo/* 2>/dev/null | awk '/drm-(resident|total)-memory/{print $1,$2,$3}' | sort -u | tr '\n' ' ')"; done
echo "== storage"; findmnt -no SOURCE,FSTYPE / ; losetup -l 2>/dev/null | tail -n +2
sync; echo 3 > /proc/sys/vm/drop_caches
f=$(ls -S /usr/lib/aarch64-linux-gnu/*.so* | head -1); t0=$(date +%s.%N); cat $f > /dev/null; echo "cold read $(du -m $f | cut -f1) MB: $(echo "$(date +%s.%N) - $t0" | bc) s"
dd if=/dev/zero of=/root/.ddtest bs=1M count=64 conv=fsync 2>&1 | tail -1; rm -f /root/.ddtest
echo "== responsiveness (flipbench, 20 arrow-key presses)"
/root/flipbench 20
echo "== zram/vm"; sysctl vm.swappiness vm.page-cluster vm.vfs_cache_pressure 2>/dev/null; cat /sys/block/zram0/comp_algorithm 2>/dev/null
echo "== end"
