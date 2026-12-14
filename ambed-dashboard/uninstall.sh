#!/bin/sh
# Removes the ambed dashboard and the ambed watchdog. ambed itself is not touched.
#   sudo ./uninstall.sh            remove both, keep settings in /etc/default
#   sudo ./uninstall.sh --purge    also remove the settings and the watchdog's state
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }

systemctl disable --now ambed-watchdog.timer ambed-dashboard.service 2>/dev/null
systemctl stop ambed-watchdog.service 2>/dev/null
rm -f /etc/systemd/system/ambed-dashboard.service \
      /etc/systemd/system/ambed-watchdog.service \
      /etc/systemd/system/ambed-watchdog.timer \
      /usr/local/sbin/ambed-watchdog
rm -rf /opt/ambed-dashboard
if [ "$1" = "--purge" ]; then
    rm -f /etc/default/ambed-dashboard /etc/default/ambed-watchdog
    rm -rf /var/lib/ambed-watchdog
    userdel ambed-dash 2>/dev/null
fi
systemctl daemon-reload
echo "Removed the ambed dashboard and watchdog."
