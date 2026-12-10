#!/bin/sh
# Live test 5: test 4 setup with the AFBD video channel latch (0x05600014
# bit 0), statistics, then 20 s to look at the screen, then restore.
cd /root/svp
rm -f /root/svp-undo.txt
for s in clocks frame; do python3 replay.py $s > /dev/null; done
python3 replay.py ma sdr > /dev/null
python3 replay.py pages sdr > /dev/null
python3 replay.py afbd > afbd5.txt
echo "== $(date +%T) running"; sleep 2
python3 statdiff.py > stat5a.txt
python3 replay.py frame > /dev/null
python3 replay.py push > /dev/null
sleep 1
python3 statdiff.py > stat5b.txt
python3 replay.py frame > /dev/null
echo "== $(date +%T) look now (20 s)"; sleep 20
python3 /root/svpstate.py dump /root/svp/state5.txt > /dev/null
echo "== $(date +%T) restore"; python3 replay.py restore | tail -1
echo "== $(date +%T) done"
