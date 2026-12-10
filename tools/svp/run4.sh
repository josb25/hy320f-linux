#!/bin/sh
# Live test 4: test 3 setup, full state dump, statistics, AFBD push in
# lib_dp_vdec order, statistics again, restore.
cd /root/svp
rm -f /root/svp-undo.txt
for s in clocks frame; do python3 replay.py $s > /dev/null; done
python3 replay.py ma sdr > /dev/null
python3 replay.py pages sdr > /dev/null
python3 replay.py afbd > /dev/null
echo "== $(date +%T) running"; sleep 2
python3 /root/svpstate.py dump /root/svp/state4.txt > /dev/null
python3 statdiff.py > stat4a.txt
python3 replay.py frame > /dev/null
python3 replay.py push > push4.txt
sleep 1
python3 statdiff.py > stat4b.txt
python3 replay.py frame > /dev/null
echo "== $(date +%T) restore"; python3 replay.py restore | tail -1
echo "== $(date +%T) done"
