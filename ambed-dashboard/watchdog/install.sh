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
# uhubctl lets the watchdog power-cycle the USB hub when a stick is stuck
if ! command -v uhubctl >/dev/null 2>&1; then
    echo "Installing uhubctl (lets the watchdog power-cycle stuck sticks)"
    if command -v apt-get >/dev/null 2>&1 && \
       { DEBIAN_FRONTEND=noninteractive apt-get install -y -qq uhubctl >/dev/null 2>&1 || \
         { apt-get update -qq >/dev/null 2>&1 && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq uhubctl >/dev/null 2>&1; }; }; then
        echo "  uhubctl $(uhubctl -v 2>/dev/null | head -1) installed"
    else
        echo "  could not install uhubctl: the watchdog still works, but can't power-cycle the hub."
        echo "  Try later:  sudo apt install uhubctl"
    fi
fi
echo "Installed. Next check:"
systemctl list-timers ambed-watchdog.timer --no-pager | sed -n 2p
echo; echo "Current status (ambed-watchdog status):"
/usr/local/sbin/ambed-watchdog status || true
