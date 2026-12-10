#!/bin/sh
# Live test 3: test 2 setup, statistics with bars / white / black input, restore.
cd /root/svp
rm -f /root/svp-undo.txt
for s in clocks frame; do python3 replay.py $s > /dev/null; done
python3 replay.py ma sdr > /dev/null
python3 replay.py pages sdr > /dev/null
python3 replay.py afbd > /dev/null
echo "== $(date +%T) running"; sleep 3
python3 statdiff.py > stat3.txt
python3 replay.py frame > /dev/null
echo "== $(date +%T) restore"; python3 replay.py restore | tail -1
echo "== $(date +%T) done"
