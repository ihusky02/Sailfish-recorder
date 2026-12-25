#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# uninstall.sh — Remove FishRecord from Sailfish OS (keeps ~/Videos/FishRecord)
set -eu

APP_NAME="harbour-fishrecord"
TOPMENU_KEY="system_settings/look_and_feel/topmenu/fishrecord/enable_switch"

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: Please run as root (devel-su ./uninstall.sh)" >&2
    exit 1
fi

DEF_USER="defaultuser"
[ -d /home/defaultuser ] || DEF_USER="nemo"
DEF_UID="$(id -u "$DEF_USER" 2>/dev/null || echo 100000)"
USER_ENV="XDG_RUNTIME_DIR=/run/user/${DEF_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${DEF_UID}/dbus/user_bus_socket"

echo "Stopping fishrecord-daemon service..."
su - "$DEF_USER" -c "${USER_ENV} systemctl --user disable --now fishrecord-daemon.service" 2>/dev/null || true

echo "Removing Quick Settings (Top Menu) shortcut from dconf..."
su - "$DEF_USER" -c "${USER_ENV} python3 - <<'PY'
import ast, subprocess

key = '/desktop/lipstick-jolla-home/topmenu_shortcuts'
entry = '${TOPMENU_KEY}'

cur = subprocess.run(['dconf', 'read', key], capture_output=True, text=True)
raw = cur.stdout.strip()
if raw:
    try:
        items = [str(x) for x in ast.literal_eval(raw) if str(x) != entry]
        val = '[' + ', '.join(repr(x) for x in items) + ']'
        subprocess.run(['dconf', 'write', key, val], check=False)
    except Exception:
        pass
PY" || true

rm -rf \
    "/usr/share/${APP_NAME}" \
    /usr/share/jolla-settings/pages/fishrecord \
    /usr/share/jolla-settings/entries/fishrecord.json \
    "/usr/share/applications/${APP_NAME}.desktop" \
    /usr/lib/systemd/user/fishrecord-daemon.service \
    /usr/local/bin/fishrecord-capture

for sz in 86 108 128 172; do
    rm -f "/usr/share/icons/hicolor/${sz}x${sz}/apps/${APP_NAME}.png"
done

su - "$DEF_USER" -c "${USER_ENV} systemctl --user daemon-reload" 2>/dev/null || true
update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
gtk-update-icon-cache -f /usr/share/icons/hicolor >/dev/null 2>&1 || true

echo "FishRecord removed. Existing recordings in /home/${DEF_USER}/Videos/FishRecord were preserved."
