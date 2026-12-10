#!/bin/bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
tmp=$(mktemp -d /tmp/h726-hdmi-check.XXXXXX)
trap 'rm -f "$tmp/rpm" "$tmp/rx" "$tmp/setup" "$tmp/state" "$tmp/controls" "$tmp/irq" "$tmp/regions" "$tmp/entry" "$tmp/cap" "$tmp/capirq"; rmdir "$tmp"' EXIT
common=(-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
        -I"$ROOT/kernel/drivers/media/platform/sunxi/hdmirx")
gcc "${common[@]}" -I"$ROOT/kernel/include/uapi/linux" "$HERE/test-rpm.c" -o "$tmp/rpm"
"$tmp/rpm"
gcc "${common[@]}" "$HERE/test-hdmirx-core.c" -o "$tmp/rx"
"$tmp/rx"
gcc "${common[@]}" "$HERE/test-rx-setup.c" -o "$tmp/setup"
"$tmp/setup"
gcc "${common[@]}" "$HERE/test-rx-state.c" -o "$tmp/state"
"$tmp/state"
gcc "${common[@]}" "$HERE/test-rx-controls.c" -o "$tmp/controls"
"$tmp/controls"
gcc "${common[@]}" "$HERE/test-rx-irq.c" -o "$tmp/irq"
"$tmp/irq"
gcc "${common[@]}" "$HERE/test-rx-entry.c" -o "$tmp/entry"
"$tmp/entry"
gcc "${common[@]}" "$HERE/test-cap-plan.c" -o "$tmp/cap"
"$tmp/cap"
gcc "${common[@]}" "$HERE/test-cap-irq.c" -o "$tmp/capirq"
"$tmp/capirq"

python3 "$HERE/gen-rx-controls.py" --check
python3 "$HERE/gen-rx-setup.py" --check
PYTHONPATH="$HERE" python3 -m unittest discover -s "$HERE" -p 'test_*.py' -v
# The unverified debug-shell zeros must never become a valid MCU observation.
: > "$tmp/regions"
python3 - "$HERE/collect-mcu-state.py" "$tmp/regions" <<'PY'
import subprocess,sys
r=subprocess.run([sys.executable,sys.argv[1],'--capture','--stock-owner-active',
                  '--adb','/does-not-exist','--serial','unused',
                  '--out','/not-created','--regions',sys.argv[2]],capture_output=True,text=True)
assert r.returncode==2 and 'outside verified diagnostic mappings' in r.stderr,r
print('Unverified mapping rejected before any device/ADB access')
PY
