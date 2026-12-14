# ambed-dashboard (with ambed-watchdog)

Dashboard 2.2.0 for `ambed.service` (AMBEd for xlxd, M0UPM brew-tetra), with the
watchdog and the ambed patches in the same package.

    ambed-dashboard/
      install.sh            installs the dashboard and the watchdog
      uninstall.sh          removes both (ambed itself is not touched)
      ambed_dashboard.py    the dashboard (Python 3 standard library only)
      ambed-dashboard.service / .default
      watchdog/             the watchdog: script, service, timer, settings, README
      ambed-patches/        source patches for ambed (see below)

## Install (on the ambed Pi)

    cd ~ && unzip -o ambed-dashboard.zip && cd ambed-dashboard && sudo ./install.sh

Dashboard only:  `sudo ./install.sh --no-watchdog`
Optional, so the watchdog can power-cycle stuck sticks:  `sudo apt install -y uhubctl`

Reinstalling keeps your settings in /etc/default/ambed-dashboard and
/etc/default/ambed-watchdog.

Remove:  `sudo ./uninstall.sh`  (add `--purge` to remove the settings as well)

## Dashboard

Open http://<pi-ip>:8095/. It follows the systemd journal and shows:

- the health of the service (running, crashed, stuck at "Initializing vocodecs",
  running with 0 channels, devices that failed to open, recent rejections, lost servers)
- **connected xlxd servers**: callsign, IP, connected / lost / reconnected, since when,
  drop-outs, streams and last stream. It needs ambed built with the server-tracking patch;
  without it, servers are listed from their stream requests only
- every mode (D-Star, DMR, M17, P25, TETRA) with its vocoder, gains and usage, and each
  output slot of every stream, including empty ones
- each USB-3003 / DVstick by serial: opened, failed (FT_OpenEx error), never opened,
  soft resets, timeouts and re-opens, busy now, streams this run, still on USB or not
- active streams with live duration, source, codec in → out and device
- streams opened vs rejected per minute over the last 2 hours
- Pi temperature (live, last hour), and under-voltage or throttling flags
- audio levels at each stage of the last tuned streams (needs TUNING_LOG=1)
- history of streams and service runs (crashes, restarts, config changes)
- watchdog actions (restarts, stick resets)
- a filterable journal tail

Settings: /etc/default/ambed-dashboard (restart ambed-dashboard after editing).
It runs as the `ambed-dash` user (in the systemd-journal group), not root.
It has no login: keep it on the LAN or Tailscale, or put it behind your reverse proxy.
JSON is at /api/state. To try it against a saved log:

    python3 ambed_dashboard.py --file ambed-log.txt --port 8095

## Watchdog

Checks ambed every minute. It restarts ambed (resetting the sticks first) when ambed is
hung at start-up, has no channels, a stick is not working, a stick keeps going
unresponsive, or the service has failed. Details are in watchdog/README.md.

    sudo ambed-watchdog status     ambed, every stick, xlxd servers, watchdog state
    sudo ambed-watchdog check      run one check now and act on it
    sudo ambed-watchdog test       run one check, only show what it would do
    sudo ambed-watchdog restart    reset the sticks and restart ambed now (--power: power-cycle the hub)
    sudo ambed-watchdog clear      forget the restart count and bad-stick history

Settings: /etc/default/ambed-watchdog (read on every check).
Log: journalctl -u ambed -t ambed-watchdog (also in the dashboard's Events).

## ambed-patches

These are patches to ambed's source, not part of the install. Build ambed from
~/xlxd on the brew-tetra branch.

- **ambed-server-tracking.patch** logs each xlxd server:
  `Server XLX247 at 172.236.8.198 connected` / `… lost (no keepalive for 30s)` / `… reconnected`.
  Only ambed/ccontroller.cpp and .h change. Applies to clean brew-tetra (10b9578).
- **ambed-fixes.patch**: TETRA tuning lines say ACELP instead of NONE; bind works before the IP is up;
  sticks closed on exit; clean stop on SIGTERM; config reloaded regularly; Restart=on-failure in the unit.
- **apply-server-tracking.py** makes the same change as ambed-server-tracking.patch, but finds
  each spot by its code. Use it when `git apply` says "patch does not apply".

Build:

    cd ~/xlxd
    git apply ~/ambed-dashboard/ambed-patches/ambed-fixes.patch
    git apply ~/ambed-dashboard/ambed-patches/ambed-server-tracking.patch \
      || python3 ~/ambed-dashboard/ambed-patches/apply-server-tracking.py ~/xlxd
    cd ambed && make clean && make LDFLAGS="-std=c++11 -pthread -L/usr/local/lib"
    sudo systemctl stop ambed && sudo make install && sudo systemctl start ambed
