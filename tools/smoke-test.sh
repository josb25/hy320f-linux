#!/bin/bash
# Read-only on-device smoke test for the HY320F mainline Linux stack.
# Exits non-zero on any version mismatch, service failure, or regression.
set -euo pipefail

fail() {
    echo "FAIL: $*" >&2
    exit 1
}

echo "=== 1. Version & branch check ==="
if [ -f /etc/hy320f-version ]; then
    cat /etc/hy320f-version
else
    echo "note: /etc/hy320f-version not present"
fi

LAUNCHER_VER="$(/usr/local/bin/rusttv-launcher-linux --version 2>&1 || true)"
echo "launcher: $LAUNCHER_VER"
case "$LAUNCHER_VER" in
    *"(hy320f@"*) ;;
    *) fail "rusttv-launcher-linux is not built from hy320f branch: $LAUNCHER_VER" ;;
esac
case "$LAUNCHER_VER" in
    *-dirty*) fail "rusttv-launcher-linux was built from a dirty tree: $LAUNCHER_VER" ;;
esac

echo "=== 2. Launcher logs & config ==="
[ -f /etc/rusttv/device.d/hy320f.toml ] || fail "missing /etc/rusttv/device.d/hy320f.toml"
[ -f /home/tv/.config/rusttv/render-height ] || fail "missing /home/tv/.config/rusttv/render-height"
echo "render-height: $(cat /home/tv/.config/rusttv/render-height)"

if [ -f /tmp/rusttv.log ]; then
    if grep -qE "TOML parse error|device\.d|hy320f\.toml" /tmp/rusttv.log; then
        grep -E "TOML parse error|device\.d|hy320f\.toml" /tmp/rusttv.log >&2 || true
        fail "launcher log has TOML/device.d warnings"
    fi
fi

echo "=== 3. Systemd services ==="
SERVICES=(
    hy320f-session
    hy320f-focus
    hy320f-keystone
    hy320f-hdmi
    hy320f-homekey
    hy320f-irkeys
    hy320f-bt
    hy320f-bt-agent
    bluetooth
    NetworkManager
    hy320f-audio-route
)
for svc in "${SERVICES[@]}"; do
    state="$(systemctl is-active "$svc" 2>/dev/null || true)"
    echo "  $svc: $state"
    [ "$state" = "active" ] || fail "service $svc is not active ($state)"
done

echo "=== 4. PipeWire default audio sink ==="
TV_UID="$(id -u tv)"
SINK_INFO="$(su - tv -c "XDG_RUNTIME_DIR=/run/user/$TV_UID wpctl inspect @DEFAULT_AUDIO_SINK@" 2>&1 || true)"
SINK_NAME="$(printf '%s\n' "$SINK_INFO" | awk -F'"' '/node\.name =/{print $2; exit}')"
echo "default sink: ${SINK_NAME:-unknown}"
if [ -e /proc/asound/H726MSP ]; then
    case "$SINK_NAME" in
        alsa_output.platform-2030000.codec.*)
            fail "H726MSP is present, but default sink fell back to raw codec ($SINK_NAME)"
            ;;
        "")
            fail "could not determine PipeWire default audio sink"
            ;;
    esac
fi

echo "=== 5. Wi-Fi & Bluetooth ==="
NM_DEV="$(nmcli -t -f DEVICE,STATE device 2>/dev/null || true)"
echo "$NM_DEV"
printf '%s\n' "$NM_DEV" | grep -q '^wlan0:connected$' || fail "wlan0 is not connected"

if command -v iw >/dev/null 2>&1; then
    PS_STATE="$(iw dev wlan0 get power_save 2>&1 || true)"
    echo "wlan0 $PS_STATE"
    iw reg get 2>/dev/null | head -n 5 || true
fi

BT_SHOW="$(bluetoothctl show 2>&1 || true)"
printf '%s\n' "$BT_SHOW" | grep -q 'Powered: yes' || fail "Bluetooth controller is not powered"
echo "Bluetooth paired:"
bluetoothctl devices Paired 2>/dev/null || true
echo "Bluetooth connected:"
bluetoothctl devices Connected 2>/dev/null || true

echo "=== 6. VA-API (Cedrus v4l2_request) ==="
[ -f /opt/hy320f-vaapi/v4l2_request_drv_video.so ] || fail "missing /opt/hy320f-vaapi/v4l2_request_drv_video.so"
if command -v vainfo >/dev/null 2>&1; then
    VA_OUT="$(su - tv -c 'LIBVA_DRIVERS_PATH=/opt/hy320f-vaapi LIBVA_DRIVER_NAME=v4l2_request vainfo --display drm --device /dev/dri/renderD128' 2>&1 || true)"
    printf '%s\n' "$VA_OUT" | grep -E 'Driver version|VAProfile' || true
    printf '%s\n' "$VA_OUT" | grep -q 'VAProfileH264High' || fail "vainfo did not report VAProfileH264High on v4l2_request"
fi

echo "=== 7. Native panel refresh modes ==="
if command -v wlr-randr >/dev/null 2>&1; then
    MODES_OUT="$(su - tv -c "XDG_RUNTIME_DIR=/run/user/$TV_UID WAYLAND_DISPLAY=wayland-0 wlr-randr" 2>&1 || true)"
    printf '%s\n' "$MODES_OUT" | grep -E '1920x1080 px' || true
    for rate in '60\.15' '59\.99' '59\.9[34]' '(49\.99|50\.00)' '(47\.9[89]|48\.00)' '47\.95'; do
        printf '%s\n' "$MODES_OUT" | grep -qE "1920x1080 px, $rate" || fail "wlr-randr missing panel rate $rate Hz"
    done
fi

echo "=== SMOKE TEST PASSED ==="
