#!/bin/sh
# Walk every OPP pair (incl. boost) under load; log synced after each step.
L=/root/dvfs.log; : > $L
P=/sys/devices/system/cpu/cpufreq/policy0
V=$(for r in /sys/class/regulator/regulator.*; do [ "$(cat $r/name)" = vdd-cpu ] && echo $r; done)
log() { echo "$*" >> $L; sync; }
for c in 1 2 3 4; do (while :; do sha256sum /usr/bin/python3* >/dev/null 2>&1; done) & done
echo 1 > /sys/devices/system/cpu/cpufreq/boost
echo userspace > $P/scaling_governor
F="480000 720000 1128000 1200000 1272000 1392000 1512000 1608000"
n=0
for r in 1 2 3; do for a in $F; do for b in $F; do
  [ $a = $b ] && continue
  echo $a > $P/scaling_setspeed; echo $b > $P/scaling_setspeed
  n=$((n+1)); log "$n $a->$b cur=$(cat $P/scaling_cur_freq) pll=$(busybox devmem 0x2001080) uV=$(cat $V/microvolts)"
done; done; done
echo 0 > /sys/devices/system/cpu/cpufreq/boost
echo schedutil > $P/scaling_governor
kill $(jobs -p) 2>/dev/null
log "DONE $n transitions; $(dmesg | grep -c 'pll-cpu') pll errors"
