#!/bin/sh
# Live test 2: Android SDR video path with the memory agent's frame stores
# moved to physical memory. 15 s between visible steps; undo with
# `python3 replay.py restore`.
cd /root/svp
for s in clocks frame; do echo "== $(date +%T) $s"; python3 replay.py $s | tail -2; done
echo "== $(date +%T) ma"; python3 replay.py ma sdr | tail -1
sleep 3
echo "== $(date +%T) pages (15 s pause before)"; sleep 15; python3 replay.py pages sdr | tail -1
echo "== $(date +%T) afbd (15 s pause before)"; sleep 15; python3 replay.py afbd | tail -1
echo "== $(date +%T) uihide (15 s pause before)"; sleep 15; python3 replay.py uihide
echo "== $(date +%T) done"
