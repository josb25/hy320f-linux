#!/bin/sh
# usage: bisect.sh PAGELIST   (clocks + selected pages; old values in undo log)
cd /root/svp
rm -f /root/svp-undo.txt
python3 replay.py clocks > /dev/null
PAGES=$1 python3 replay.py pages sdr | grep -c " -> "
