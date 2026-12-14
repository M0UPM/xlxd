#!/bin/sh
# Installs the ambed dashboard (web page on port 8095) and the ambed watchdog
# (checks ambed every minute, restarts it and resets sticks when needed).
#
#   sudo ./install.sh                 dashboard + watchdog
#   sudo ./install.sh --no-watchdog   dashboard only
#
# Your settings in /etc/default/ambed-dashboard and /etc/default/ambed-watchdog
# are kept when you reinstall.
set -e
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
cd "$(dirname "$0")"

WATCHDOG=1
[ "$1" = "--no-watchdog" ] && WATCHDOG=0

echo "== ambed dashboard"
id ambed-dash >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin ambed-dash
usermod -aG systemd-journal,video ambed-dash
install -d /opt/ambed-dashboard
install -m 755 ambed_dashboard.py /opt/ambed-dashboard/ambed_dashboard.py
install -d -m 755 /opt/ambed-dashboard/fonts
install -m 644 fonts/*.woff2 fonts/OFL.txt /opt/ambed-dashboard/fonts/
[ -f /etc/default/ambed-dashboard ] || install -m 644 ambed-dashboard.default /etc/default/ambed-dashboard
install -m 644 ambed-dashboard.service /etc/systemd/system/ambed-dashboard.service
systemctl daemon-reload
systemctl enable ambed-dashboard >/dev/null 2>&1
systemctl restart ambed-dashboard
sleep 1
systemctl --no-pager --lines=2 status ambed-dashboard || true
. /etc/default/ambed-dashboard

if [ "$WATCHDOG" = 1 ]; then
    echo
    echo "== ambed watchdog"
    sh ./watchdog/install.sh
fi

echo
echo "Dashboard: http://$(hostname -I | awk '{print $1}'):${AMBED_DASH_PORT:-8095}/"
