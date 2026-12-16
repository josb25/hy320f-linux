#!/bin/bash
# Deploy tested HY320F configs, services, and built RustTV launcher to a live projector.
# Usage: ./tools/deploy-to-device.sh [root@hy320f.local] [--allow-dirty]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
RUSTTV_DIR="${RUSTTV_DIR:-$(cd "$ROOT/.." && pwd)/rusttv}"

TARGET="root@hy320f.local"
ALLOW_DIRTY=0
for arg in "$@"; do
    case "$arg" in
        --allow-dirty) ALLOW_DIRTY=1 ;;
        -h|--help)
            echo "usage: $0 [root@hy320f.local] [--allow-dirty]"
            exit 0
            ;;
        *) TARGET="$arg" ;;
    esac
done

check_repo() {
    local dir="$1" expected_branch="$2" name="$3"
    local branch dirty
    branch="$(git -C "$dir" rev-parse --abbrev-ref HEAD)"
    if [ "$branch" != "$expected_branch" ]; then
        echo "error: $name is on branch '$branch', expected '$expected_branch'" >&2
        exit 1
    fi
    dirty="$(git -C "$dir" status --porcelain)"
    if [ -n "$dirty" ] && [ "$ALLOW_DIRTY" -ne 1 ]; then
        echo "error: $name has uncommitted changes (commit first or pass --allow-dirty):" >&2
        printf '%s\n' "$dirty" >&2
        exit 1
    fi
}

check_repo "$ROOT" "main" "hy320f-linux"
LINUX_BRANCH="$(git -C "$ROOT" rev-parse --abbrev-ref HEAD)"
LINUX_SHA="$(git -C "$ROOT" rev-parse --short HEAD)"
[ -n "$(git -C "$ROOT" status --porcelain)" ] && LINUX_SHA="${LINUX_SHA}-dirty"

RUSTTV_BRANCH="unknown"
RUSTTV_SHA="unknown"
if [ -d "$RUSTTV_DIR/.git" ]; then
    check_repo "$RUSTTV_DIR" "hy320f" "rusttv"
    RUSTTV_BRANCH="$(git -C "$RUSTTV_DIR" rev-parse --abbrev-ref HEAD)"
    RUSTTV_SHA="$(git -C "$RUSTTV_DIR" rev-parse --short HEAD)"
    [ -n "$(git -C "$RUSTTV_DIR" status --porcelain)" ] && RUSTTV_SHA="${RUSTTV_SHA}-dirty"

    if [ -f "$ROOT/rusttv.rev" ]; then
        PINNED="$(tr -d '[:space:]' < "$ROOT/rusttv.rev")"
        ACTUAL="$(git -C "$RUSTTV_DIR" rev-parse HEAD)"
        if [ "$PINNED" != "$ACTUAL" ] && [ "$ALLOW_DIRTY" -ne 1 ]; then
            echo "error: rusttv HEAD ($ACTUAL) does not match hy320f-linux/rusttv.rev ($PINNED)" >&2
            exit 1
        fi
    fi
fi

STAGE="$(mktemp -d /tmp/hy320f-deploy.XXXXXX)"
cleanup() { rm -rf "$STAGE"; }
trap cleanup EXIT

install -D -m755 "$ROOT/tools/hy320f-audio-route" "$STAGE/usr/local/sbin/hy320f-audio-route"
install -D -m644 "$ROOT/config/hy320f-audio-route.service" "$STAGE/etc/systemd/system/hy320f-audio-route.service"
install -D -m755 "$ROOT/tools/hdmi/hdmid.py" "$STAGE/usr/local/lib/hy320f-hdmi/hdmid.py"
install -D -m644 "$ROOT/config/NetworkManager/50-hy320f-wifi.conf" "$STAGE/etc/NetworkManager/conf.d/hy320f-wifi.conf"
install -D -m644 "$ROOT/config/bluetooth/main.conf" "$STAGE/etc/bluetooth/main.conf"
install -D -m755 "$ROOT/tools/hy320f-bt-autoconnect" "$STAGE/usr/local/sbin/hy320f-bt-autoconnect"
install -D -m644 "$ROOT/config/hy320f-bt-autoconnect.service" "$STAGE/etc/systemd/system/hy320f-bt-autoconnect.service"
install -D -m644 "$ROOT/config/rusttv/hy320f-device.toml" "$STAGE/etc/rusttv/device.d/hy320f.toml"
install -D -m644 "$ROOT/config/rusttv/linux.toml" "$STAGE/home/tv/.config/rusttv/linux.toml"
install -D -m644 "$ROOT/config/environment.d/60-hy320f-vaapi.conf" "$STAGE/etc/environment.d/60-hy320f-vaapi.conf"
install -D -m644 "$ROOT/config/profile.d/hy320f-vaapi.sh" "$STAGE/etc/profile.d/hy320f-vaapi.sh"
install -D -m644 "$ROOT/config/flatpak/global" "$STAGE/home/tv/.local/share/flatpak/overrides/global"
install -D -m644 "$ROOT/config/uxplay/hy320f-airplay-view@.service" "$STAGE/etc/systemd/user/hy320f-airplay-view@.service"
install -D -m755 "$ROOT/tools/hy320f-refresh" "$STAGE/usr/local/bin/hy320f-refresh"
install -D -m755 "$ROOT/tools/hy320f-brightness" "$STAGE/usr/local/bin/hy320f-brightness"
install -D -m644 "$ROOT/config/udev/60-hy320f-backlight.rules" "$STAGE/etc/udev/rules.d/60-hy320f-backlight.rules"
install -D -m644 "$ROOT/config/mpv/mpv.conf" "$STAGE/home/tv/.config/mpv/mpv.conf"
install -D -m644 "$ROOT/config/mpv/scripts/hy320f-refresh.lua" "$STAGE/home/tv/.config/mpv/scripts/hy320f-refresh.lua"
install -D -m644 "$ROOT/config/kodi/service.hy320f.refresh/addon.xml" "$STAGE/home/tv/.kodi/addons/service.hy320f.refresh/addon.xml"
install -D -m644 "$ROOT/config/kodi/service.hy320f.refresh/service.py" "$STAGE/home/tv/.kodi/addons/service.hy320f.refresh/service.py"
install -D -m755 "$ROOT/tools/cobalt/hy320f-youtube" "$STAGE/usr/local/bin/hy320f-youtube"
install -D -m755 "$ROOT/tools/smoke-test.sh" "$STAGE/usr/local/bin/hy320f-smoke-test"

if [ -f "$ROOT/out/vaapi/v4l2_request_drv_video.so" ]; then
    install -D -m755 "$ROOT/out/vaapi/v4l2_request_drv_video.so" "$STAGE/opt/hy320f-vaapi/v4l2_request_drv_video.so"
    install -d "$STAGE/usr/lib/aarch64-linux-gnu/dri"
    ln -sf /opt/hy320f-vaapi/v4l2_request_drv_video.so "$STAGE/usr/lib/aarch64-linux-gnu/dri/v4l2_request_drv_video.so"
fi

HAS_COBALT=0
if [ -x "$ROOT/out/cobalt-25/loader_app" ]; then
    HAS_COBALT=1
    install -D -m755 "$ROOT/out/cobalt-25/loader_app" "$STAGE/opt/cobalt-25/loader_app.new"
fi

HAS_LAUNCHER=0
if [ -x "$ROOT/out/rusttv/rusttv-launcher-linux" ]; then
    HAS_LAUNCHER=1
    install -D -m755 "$ROOT/out/rusttv/rusttv-launcher-linux" "$STAGE/usr/local/bin/rusttv-launcher-linux.new"
fi

HAS_THEMES=0
if [ -d "$ROOT/out/rusttv/themes" ]; then
    HAS_THEMES=1
    mkdir -p "$STAGE/home/tv/.config/rusttv/themes"
    cp -a "$ROOT/out/rusttv/themes/." "$STAGE/home/tv/.config/rusttv/themes/"
fi

cat > "$STAGE/etc/hy320f-version" <<EOF
hy320f-linux: ${LINUX_BRANCH}@${LINUX_SHA}
rusttv: ${RUSTTV_BRANCH}@${RUSTTV_SHA}
deployed: $(date -Iseconds)
EOF

chmod 755 "$STAGE"
TAR_DIRS=(etc home usr)
[ -d "$STAGE/opt" ] && TAR_DIRS+=(opt)
echo ">> deploying to $TARGET (hy320f-linux ${LINUX_BRANCH}@${LINUX_SHA}, rusttv ${RUSTTV_BRANCH}@${RUSTTV_SHA})"
tar -C "$STAGE" -cf - "${TAR_DIRS[@]}" | ssh "$TARGET" 'tar -C / -xpf - --no-same-owner --no-overwrite-dir'

ssh "$TARGET" bash -s "$HAS_LAUNCHER" "$HAS_THEMES" "$HAS_COBALT" <<'REMOTE'
set -euo pipefail
HAS_LAUNCHER="$1"
HAS_THEMES="$2"
HAS_COBALT="$3"

if [ "$HAS_LAUNCHER" = 1 ]; then
    mv -f /usr/local/bin/rusttv-launcher-linux.new /usr/local/bin/rusttv-launcher-linux
fi

if [ "$HAS_COBALT" = 1 ]; then
    if [ -f /opt/cobalt-25/content/app/cobalt/lib/libcobalt.so ]; then
        mv -f /opt/cobalt-25/loader_app.new /opt/cobalt-25/loader_app
        rm -f /opt/cobalt-25/loader_app.old /opt/cobalt-25/loader_app.orig
    else
        rm -f /opt/cobalt-25/loader_app.new
    fi
fi

rm -rf /usr/local/bin/kodi /usr/local/bin/mpv /opt/hy320f-ffmpeg /opt/hy320f-mpv

if [ -f /home/tv/.kodi/userdata/guisettings.xml ] && grep -q 'videoplayer.useprimedecoder">true<' /home/tv/.kodi/userdata/guisettings.xml; then
    sed -i 's/\(<setting id="videoplayer\.useprimedecoder"[^>]*>\)true\(<\/setting>\)/\1false\2/' /home/tv/.kodi/userdata/guisettings.xml
    chown tv:tv /home/tv/.kodi/userdata/guisettings.xml
fi

chown tv:tv /home/tv/.config/rusttv/linux.toml
chown -R tv:tv /home/tv/.local/share/flatpak/overrides /home/tv/.config/mpv /home/tv/.kodi/addons/service.hy320f.refresh
python3 - <<'PY'
import glob, sqlite3
for path in sorted(glob.glob("/home/tv/.kodi/userdata/Database/Addons*.db")):
    conn = sqlite3.connect(path)
    cur = conn.execute("SELECT id FROM installed WHERE addonID=?", ("service.hy320f.refresh",))
    if cur.fetchone():
        conn.execute("UPDATE installed SET enabled=1, disabledReason=0 WHERE addonID=?", ("service.hy320f.refresh",))
    else:
        conn.execute(
            "INSERT INTO installed (addonID, enabled, installDate, lastUpdated, lastUsed, origin, disabledReason) "
            "VALUES (?, 1, datetime('now'), datetime('now'), datetime('now'), '', 0)",
            ("service.hy320f.refresh",),
        )
    conn.commit()
    conn.close()
PY
if [ "$HAS_THEMES" = 1 ]; then
    chown -R tv:tv /home/tv/.config/rusttv/themes
fi

touch /etc/environment
grep -q '^LIBVA_DRIVERS_PATH=' /etc/environment || printf 'LIBVA_DRIVERS_PATH=/opt/hy320f-vaapi\n' >> /etc/environment
grep -q '^LIBVA_DRIVER_NAME=' /etc/environment || printf 'LIBVA_DRIVER_NAME=v4l2_request\n' >> /etc/environment

WP_NODES="/home/tv/.local/state/wireplumber/default-nodes"
if [ -f "$WP_NODES" ] && grep -q 'alsa_output\.platform-2030000\.codec' "$WP_NODES"; then
    sed -i '/alsa_output\.platform-2030000\.codec/d' "$WP_NODES"
    chown tv:tv "$WP_NODES"
fi

systemctl daemon-reload
udevadm control --reload-rules >/dev/null 2>&1 && udevadm trigger -s backlight >/dev/null 2>&1 || true
chgrp video /sys/class/backlight/*/brightness 2>/dev/null && chmod 0664 /sys/class/backlight/*/brightness 2>/dev/null || true
systemctl enable hy320f-bt-autoconnect.service >/dev/null 2>&1 || true
systemctl restart hy320f-audio-route.service
systemctl reload NetworkManager || true
iw dev wlan0 set power_save off 2>/dev/null || true
systemctl restart bluetooth || true
systemctl start --no-block hy320f-bt-autoconnect.service || true
systemctl reset-failed hy320f-session >/dev/null 2>&1 || true
systemctl restart hy320f-session
su -l tv -c "XDG_RUNTIME_DIR=/run/user/1000 systemctl --user daemon-reload" >/dev/null 2>&1 || true

sleep 5
/usr/local/bin/hy320f-smoke-test
REMOTE
