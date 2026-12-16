#!/bin/bash
# Cardputer-KVM - Raspberry Pi side (PiKVM)
#   sudo ./install.sh 192.168.4.1                      (Pi already on the Cardputer's network)
#   sudo ./install.sh 192.168.4.1 CardKVM-AB12 password (also connects the Pi's WiFi)
set -e
[ "$(id -u)" = 0 ] || { echo "Run with sudo (or as root)"; exit 1; }
HOST="$1"; SSID="$2"; PASS="$3"
if ! [[ "$HOST" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "usage: $0 <Cardputer IP> [WiFi network name] [password]"
    echo "e.g.:  $0 192.168.4.1 CardKVM-8810 password   (the Cardputer's hotspot)"
    exit 1
fi
cd "$(dirname "$0")"
rw || true
trap 'ro >/dev/null 2>&1 || true' EXIT

echo "== cardkvm-net service"
install -m 644 cardkvm-net.service /etc/systemd/system/
install -m 755 cardkvm-mode cardkvm-net cardkvm-video /usr/local/bin/
install -m 644 cardkvm-video.service /etc/systemd/system/
install -d /usr/local/share/cardkvm/xterm
install -m 644 xterm/xterm.js xterm/addon-fit.js xterm/xterm.css xterm/LICENSE /usr/local/share/cardkvm/xterm/
printf 'CARDKVM_HOST=%s\nCARDKVM_PORT=5005\n' "$HOST" > /etc/kvmd/cardkvm-net.env

echo "== video, preview and terminal for the Cardputer and its page (port 8099)"
if ! grep -qs CARDKVM_VIDEO_TOKEN /etc/kvmd/cardkvm-video.env; then
    TOK=$(tr -dc 'a-z0-9' < /dev/urandom | head -c 10)
    printf 'CARDKVM_VIDEO_TOKEN=%s\nCARDKVM_VIDEO_PORT=8099\n' "$TOK" > /etc/kvmd/cardkvm-video.env
    chmod 640 /etc/kvmd/cardkvm-video.env
fi
mkdir -p /etc/kvmd/override.d
# ustreamer always on; start at 1280x720 (1080p from the dongle is too heavy for the Pi 3 WiFi).
# The page or the PiKVM menu can still change it until the next restart.
printf 'kvmd:\n    streamer:\n        forever: true\n        resolution:\n            default: 1280x720\n' > /etc/kvmd/override.d/91-cardkvm-video.yaml
systemctl enable cardkvm-video

echo "== config PiKVM"
OV=/etc/kvmd/override.yaml
if [ -f $OV ] && python3 -c "import yaml,sys; d=yaml.safe_load(open('$OV')) or {}; sys.exit(0 if 'hid' in (d.get('kvmd') or {}) else 1)"; then
    cp $OV $OV.before-cardkvm
    python3 - "$OV" <<'PY'
import sys, yaml
p = sys.argv[1]
d = yaml.safe_load(open(p)) or {}
del d['kvmd']['hid']
if not d['kvmd']: del d['kvmd']
open(p, 'w').write(yaml.safe_dump(d, sort_keys=False) if d else '{}\n')
PY
    echo "   removed the hid section from override.yaml (copy in $OV.before-cardkvm)"
fi

if [ -n "$SSID" ]; then
    echo "== Pi WiFi -> $SSID"
    [ -f /etc/systemd/network/wlan0.network ] || cat > /etc/systemd/network/wlan0.network <<'EOT'
[Match]
Name=wlan0

[Network]
DHCP=yes
DNSSEC=no

[DHCP]
ClientIdentifier=mac
EOT
    wpa_passphrase "$SSID" "$PASS" > /etc/wpa_supplicant/wpa_supplicant-wlan0.conf
    chmod 640 /etc/wpa_supplicant/wpa_supplicant-wlan0.conf
    systemctl enable wpa_supplicant@wlan0.service
    systemctl restart wpa_supplicant@wlan0.service systemd-networkd || true
fi

systemctl daemon-reload
ro || true
cardkvm-mode wifi
echo
systemctl restart cardkvm-video
echo "Ready. Check with:  cardkvm-mode status   and   journalctl -u cardkvm-net -f"
