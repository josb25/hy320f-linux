#!/bin/sh
# App start benchmark: time from exec to the window appearing in KWin
# (a KWin script logs windowAdded with a timestamp). Cold = page cache
# dropped first, warm = second start. Usage: appbench.sh [label]
L=${1:-run}; U=$(id -u tv); RT=/run/user/$U
asuser() { runuser -u tv -- env XDG_RUNTIME_DIR=$RT WAYLAND_DISPLAY=wayland-0 QT_QPA_PLATFORM=wayland DBUS_SESSION_BUS_ADDRESS=unix:path=$RT/bus "$@"; }
JS=/tmp/winlog.js
echo 'workspace.windowAdded.connect(function(w){ print("WINADD " + Date.now() + " " + w.resourceClass); });' > $JS; chmod 644 $JS
asuser qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript winlog >/dev/null 2>&1
id=$(asuser qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript $JS winlog)
asuser qdbus6 org.kde.KWin /Scripting/Script$id org.kde.kwin.Script.run >/dev/null 2>&1
ms() { date +%s%3N; }
run() { # name cmd...
	n=$1; shift
	for mode in cold warm; do
		[ $mode = cold ] && { sync; echo 3 > /proc/sys/vm/drop_caches; }
		since=$(date '+%Y-%m-%d %H:%M:%S'); t0=$(ms)
		asuser setsid "$@" >/dev/null 2>&1 &
		t=""; for i in $(seq 1 300); do
			t=$(journalctl --since "$since" -o cat --no-pager 2>/dev/null | sed -n 's/.*WINADD \([0-9]*\) .*/\1/p' | head -1)
			[ -n "$t" ] && break; sleep 0.1; done
		[ -n "$t" ] && echo "$L $n $mode: $((t - t0)) ms" || echo "$L $n $mode: no window in 30 s"
		sleep 2; pkill -f "$1" ; sleep 2
	done
}
run konsole konsole
run systemsettings systemsettings
run bigscreen-settings plasma-bigscreen-settings
asuser qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript winlog >/dev/null 2>&1
