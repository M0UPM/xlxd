#!/bin/sh
# Installs ambed (built from github.com/m0glj/xlxd), the ambed dashboard (web page on
# port 8095) and the ambed watchdog (checks ambed every minute, restarts it and resets
# sticks when needed).
#
#   sudo ./install.sh                  ambed + dashboard + watchdog
#   sudo ./install.sh --no-ambed       dashboard + watchdog only (ambed left as it is)
#   sudo ./install.sh --no-watchdog    leave out the watchdog
#   ./install.sh --check               only show what this Pi has and needs
#                                      (e.g. which FTDI driver file), change nothing
#
# Options passed on to the ambed build (see ./install-ambed.sh --help):
#   --branch B  --repo URL  --src DIR  --listen-ip IP  --ftdi FILE.tgz
#
# Kept when you reinstall: /ambed/ambed.ini, /etc/default/ambed-dashboard and
# /etc/default/ambed-watchdog.
set -e
cd "$(dirname "$0")"
[ "$1" = "--check" ] && exec sh ./install-ambed.sh --check
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }

AMBED=1
WATCHDOG=1
AMBED_ARGS=""
while [ $# -gt 0 ]; do
    case "$1" in
        --no-ambed)    AMBED=0; shift ;;
        --no-watchdog) WATCHDOG=0; shift ;;
        --branch|--repo|--src|--listen-ip|--ftdi)
            [ $# -ge 2 ] || { echo "$1 needs a value"; exit 1; }
            AMBED_ARGS="$AMBED_ARGS $1 $2"; shift 2 ;;
        --check) exec sh ./install-ambed.sh --check ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $1 (see --help)"; exit 1 ;;
    esac
done

echo "ambed-dashboard $(cat VERSION 2>/dev/null || echo '?')"
echo
if [ "$AMBED" = 1 ]; then
    echo "== ambed (build from GitHub)"
    # shellcheck disable=SC2086  # word splitting of the option list is intended
    sh ./install-ambed.sh $AMBED_ARGS
    echo
fi

echo "== ambed dashboard"
id ambed-dash >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin ambed-dash
usermod -aG systemd-journal,video ambed-dash
install -d /opt/ambed-dashboard
install -m 755 ambed_dashboard.py /opt/ambed-dashboard/ambed_dashboard.py
install -m 644 VERSION /opt/ambed-dashboard/VERSION
install -d -m 755 /opt/ambed-dashboard/fonts
install -m 644 fonts/*.woff2 fonts/OFL.txt /opt/ambed-dashboard/fonts/
[ -f /etc/default/ambed-dashboard ] || install -m 644 ambed-dashboard.default /etc/default/ambed-dashboard
install -m 644 ambed-dashboard.service /etc/systemd/system/ambed-dashboard.service
systemctl daemon-reload
systemctl enable ambed-dashboard >/dev/null 2>&1
systemctl restart ambed-dashboard
sleep 1
systemctl --no-pager --lines=2 status ambed-dashboard || true
# shellcheck source=/dev/null
. /etc/default/ambed-dashboard

if [ "$WATCHDOG" = 1 ]; then
    echo
    echo "== ambed watchdog"
    sh ./watchdog/install.sh
fi

echo
echo "Dashboard: http://$(hostname -I | awk '{print $1}'):${AMBED_DASH_PORT:-8095}/"
