#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
#
# install.sh — Install FishRecord (harbour-fishrecord) on Sailfish OS 4/5
#
# Usage:
#   From PC over USB/Wi-Fi SSH:  ./install.sh 192.168.2.15
#                                ./install.sh root@<device-ip>
#   Directly on phone:           devel-su ./install.sh --local
#
# Optional flags:
#   --restart-lipstick     Restart lipstick after installing Top Menu toggle
set -eu

APP_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
APP_NAME="harbour-fishrecord"
TOPMENU_KEY="system_settings/look_and_feel/topmenu/fishrecord/enable_switch"

LOCAL_MODE=0
RESTART_LIPSTICK=0
REMOTE=""

for arg in "$@"; do
    case "$arg" in
        --local)            LOCAL_MODE=1 ;;
        --restart-lipstick) RESTART_LIPSTICK=1 ;;
        -h|--help)
            sed -n '3,14p' "$0"
            exit 0
            ;;
        *)
            if [ -z "$REMOTE" ]; then
                REMOTE="$arg"
            else
                echo "Unknown argument: $arg" >&2
                exit 1
            fi
            ;;
    esac
done

# Remote SSH install mode (when a target host is provided and --local is not set)
if [ "$LOCAL_MODE" -eq 0 ] && [ -n "$REMOTE" ]; then
    case "$REMOTE" in
        *@*) SSH_TARGET="$REMOTE" ;;
        *)   SSH_TARGET="root@${REMOTE}" ;;
    esac
    EXTRA="--local"
    [ "$RESTART_LIPSTICK" -eq 1 ] && EXTRA="$EXTRA --restart-lipstick"

    echo "[1/3] Uploading FishRecord to ${SSH_TARGET}..."
    ssh "$SSH_TARGET" "rm -rf /tmp/${APP_NAME}-install && mkdir -p /tmp/${APP_NAME}-install"
    tar -cf - --exclude='.git' --exclude='__pycache__' --exclude='*.pyc' --exclude='src/fishrecord-capture' -C "${APP_DIR}" . \
        | ssh "$SSH_TARGET" "tar -xf - -C /tmp/${APP_NAME}-install"
    echo "[2/3] Building and installing on device..."
    if [ -t 0 ]; then
        ssh -t "$SSH_TARGET" "chmod +x /tmp/${APP_NAME}-install/install.sh && /tmp/${APP_NAME}-install/install.sh ${EXTRA}"
    else
        ssh "$SSH_TARGET" "chmod +x /tmp/${APP_NAME}-install/install.sh && /tmp/${APP_NAME}-install/install.sh ${EXTRA}"
    fi
    echo "[3/3] Cleaning up temporary files..."
    ssh "$SSH_TARGET" "rm -rf /tmp/${APP_NAME}-install"
    exit 0
fi

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: Please run as root (devel-su ./install.sh --local) or pass a device IP (./install.sh 192.168.2.15)" >&2
    exit 1
fi

DEF_USER="defaultuser"
[ -d /home/defaultuser ] || DEF_USER="nemo"
DEF_UID="$(id -u "$DEF_USER" 2>/dev/null || echo 100000)"
USER_ENV="XDG_RUNTIME_DIR=/run/user/${DEF_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${DEF_UID}/dbus/user_bus_socket WAYLAND_DISPLAY=../../display/wayland-0"

pkg_install() {
    if command -v pkcon >/dev/null 2>&1; then
        pkcon -y install "$@" 2>/dev/null && return 0
    fi
    if command -v zypper >/dev/null 2>&1; then
        zypper --non-interactive install "$@" 2>/dev/null && return 0
    fi
    return 1
}

echo "=== [1/6] Checking build and runtime dependencies ==="
NEED_PKGS=""
command -v gcc >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS gcc"
command -v make >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS make"
[ -f /usr/include/wayland-client.h ] || NEED_PKGS="$NEED_PKGS wayland-devel"
command -v ffmpeg >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS ffmpeg-tools"
command -v sailfish-qml >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS libsailfishapp-launcher"
python3 -c "import dbus, gi" >/dev/null 2>&1 || NEED_PKGS="$NEED_PKGS python3-dbus python3-gobject"

if [ -n "$NEED_PKGS" ]; then
    echo "Installing missing packages:${NEED_PKGS}"
    # shellcheck disable=SC2086
    pkg_install $NEED_PKGS || echo "WARNING: Some packages could not be auto-installed (${NEED_PKGS})."
fi

echo "=== [2/6] Building native Wayland Lipstick capture engine ==="
if ! command -v gcc >/dev/null 2>&1 || [ ! -f /usr/include/wayland-client.h ]; then
    echo "ERROR: gcc and wayland-devel are required to build fishrecord-capture." >&2
    echo "Run: devel-su pkcon install gcc wayland-devel" >&2
    exit 1
fi
make -C "${APP_DIR}/src" clean all
install -Dm755 "${APP_DIR}/src/fishrecord-capture" /usr/local/bin/fishrecord-capture

if getent group privileged >/dev/null 2>&1; then
    chown root:privileged /usr/local/bin/fishrecord-capture
    chmod 2755 /usr/local/bin/fishrecord-capture
    echo "[OK] Granted setgid 'privileged' to /usr/local/bin/fishrecord-capture"
else
    echo "WARNING: Group 'privileged' not found; Lipstick may reject screen capture." >&2
fi

echo "=== [3/6] Installing FishRecord app, daemon, and icons ==="
mkdir -p \
    "/usr/share/${APP_NAME}/qml/pages" \
    "/usr/share/${APP_NAME}/qml/cover" \
    "/usr/share/${APP_NAME}/daemon" \
    "/usr/share/${APP_NAME}/icons" \
    /usr/share/applications \
    /usr/lib/systemd/user \
    /usr/share/jolla-settings/entries \
    /usr/share/jolla-settings/pages/fishrecord

cp -a "${APP_DIR}/qml/"* "/usr/share/${APP_NAME}/qml/"
cp -a "${APP_DIR}/daemon/fishrecord-daemon.py" "/usr/share/${APP_NAME}/daemon/fishrecord-daemon.py"
cp -a "${APP_DIR}/VERSION" "/usr/share/${APP_NAME}/VERSION"
cp -a "${APP_DIR}/${APP_NAME}.desktop" "/usr/share/applications/${APP_NAME}.desktop"
cp -a "${APP_DIR}/systemd/fishrecord-daemon.service" /usr/lib/systemd/user/fishrecord-daemon.service

for icon_name in icon-m-fishrecord.png icon-m-fishrecord-active.png; do
    if [ -f "${APP_DIR}/icons/${icon_name}" ]; then
        cp -a "${APP_DIR}/icons/${icon_name}" "/usr/share/${APP_NAME}/icons/${icon_name}"
        chmod 0644 "/usr/share/${APP_NAME}/icons/${icon_name}"
    fi
done

for sz in 86 108 128 172; do
    if [ -f "${APP_DIR}/icons/${APP_NAME}-${sz}.png" ]; then
        mkdir -p "/usr/share/icons/hicolor/${sz}x${sz}/apps"
        cp -a "${APP_DIR}/icons/${APP_NAME}-${sz}.png" \
              "/usr/share/icons/hicolor/${sz}x${sz}/apps/${APP_NAME}.png"
        chmod 0644 "/usr/share/icons/hicolor/${sz}x${sz}/apps/${APP_NAME}.png"
    fi
done

find "/usr/share/${APP_NAME}" -type d -exec chmod 0755 {} +
find "/usr/share/${APP_NAME}/qml" -type f -exec chmod 0644 {} +
chmod 0755 "/usr/share/${APP_NAME}/daemon/fishrecord-daemon.py"
chmod 0644 "/usr/share/applications/${APP_NAME}.desktop" /usr/lib/systemd/user/fishrecord-daemon.service
chown -R root:root \
    "/usr/share/${APP_NAME}" \
    "/usr/share/applications/${APP_NAME}.desktop" \
    /usr/lib/systemd/user/fishrecord-daemon.service

echo "=== [4/6] Installing Quick Settings (Top Menu) toggle ==="
cp -a "${APP_DIR}/topmenu/fishrecord.json" /usr/share/jolla-settings/entries/fishrecord.json
cp -a "${APP_DIR}/topmenu/EnableSwitch.qml" /usr/share/jolla-settings/pages/fishrecord/EnableSwitch.qml
chmod 0644 /usr/share/jolla-settings/entries/fishrecord.json /usr/share/jolla-settings/pages/fishrecord/EnableSwitch.qml
chown -R root:root /usr/share/jolla-settings/entries/fishrecord.json /usr/share/jolla-settings/pages/fishrecord

# Register Quick Settings shortcut in dconf while preserving existing shortcuts
su - "$DEF_USER" -c "${USER_ENV} python3 - <<'PY'
import ast, subprocess

key = '/desktop/lipstick-jolla-home/topmenu_shortcuts'
entry = '${TOPMENU_KEY}'

cur = subprocess.run(['dconf', 'read', key], capture_output=True, text=True)
raw = cur.stdout.strip()
items = []
if raw:
    try:
        parsed = ast.literal_eval(raw)
        if isinstance(parsed, list):
            items = [str(x) for x in parsed]
    except Exception:
        items = []

if entry not in items:
    items.append(entry)
    val = '[' + ', '.join(repr(x) for x in items) + ']'
    subprocess.run(['dconf', 'write', key, val], check=False)
    print('[OK] Added FishRecord toggle to Quick Settings (Top Menu).')
else:
    print('[OK] FishRecord toggle is already enabled in Quick Settings.')
PY" || echo "NOTE: Enable the FishRecord toggle manually under Settings -> Top Menu."

echo "=== [5/6] Enabling and starting fishrecord-daemon user service ==="
su - "$DEF_USER" -c "${USER_ENV} systemctl --user daemon-reload && ${USER_ENV} systemctl --user enable --now fishrecord-daemon.service && ${USER_ENV} systemctl --user restart fishrecord-daemon.service" || true

update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
gtk-update-icon-cache -f /usr/share/icons/hicolor >/dev/null 2>&1 || true

echo "=== [6/6] Verifying Lipstick recorder access ==="
su - "$DEF_USER" -c "${USER_ENV} /usr/local/bin/fishrecord-capture --probe" || echo "NOTE: Probe will succeed once Lipstick session is active."

if [ "$RESTART_LIPSTICK" -eq 1 ]; then
    echo "Restarting Lipstick to reload Quick Settings entries..."
    su - "$DEF_USER" -c "${USER_ENV} systemctl --user restart lipstick.service" || true
fi

echo ""
echo "======================================================================"
echo "FishRecord installed successfully!"
echo "- App Grid:       FishRecord / Nagrywanie ekranu"
echo "- Quick Settings: Swipe down Top Menu (or Settings -> Top Menu)"
echo "- Recordings dir: /home/${DEF_USER}/Videos/FishRecord"
echo "Note: If the Quick Settings icon doesn't appear immediately, toggle it"
echo "      once in Settings -> Top Menu or restart Lipstick / reboot."
echo "======================================================================"
