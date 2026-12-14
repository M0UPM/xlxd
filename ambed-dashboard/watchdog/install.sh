#!/bin/sh
# Installs the ambed watchdog (script + timer). Run with sudo from this folder.
set -e
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
cd "$(dirname "$0")"
install -m 755 ambed-watchdog.sh /usr/local/sbin/ambed-watchdog
[ -f /etc/default/ambed-watchdog ] || install -m 644 ambed-watchdog.default /etc/default/ambed-watchdog
install -m 644 ambed-watchdog.service /etc/systemd/system/ambed-watchdog.service
install -m 644 ambed-watchdog.timer /etc/systemd/system/ambed-watchdog.timer
systemctl daemon-reload
systemctl enable --now ambed-watchdog.timer
command -v uhubctl >/dev/null || echo "Tip: sudo apt install uhubctl  — lets the watchdog power-cycle stuck sticks"
echo "Installed. Next check:"
systemctl list-timers ambed-watchdog.timer --no-pager | sed -n 2p
echo; echo "Current status (ambed-watchdog status):"
/usr/local/sbin/ambed-watchdog status || true
