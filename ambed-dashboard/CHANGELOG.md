# Changelog

One version number for the whole package: dashboard, watchdog and installer.
The ambed build that install.sh installs is recorded in /ambed/BUILD and shown on the
dashboard next to the AMBEd version.

## 2.4.0 (2026-12-17)

First release built and tested as a complete install.

- **CPU load** on the dashboard: % busy (live and last hour), ambed's own share,
  load average and core count; a warning when the CPU stays over 90% for a minute
- Status tiles laid out 3 × 3 (Pi temperature and CPU load together)
- Vocoder Devices and Events full width; EOF removed from the side menu
- Version shown on the dashboard, by `ambed-watchdog --version` and by the installer;
  the installed ambed build (commit, branch, date) shown in the dashboard header
- **install.sh builds and installs ambed** from github.com/m0glj/xlxd
  (`ambed-dashboard` branch), keeping /ambed/ambed.ini, ambed.prev and ambed.service.bak
- FTDI D2XX driver 1.4.36 downloaded for the Pi's processor (arm-v8, arm-v7-hf,
  arm-v6-hf, x86_64) and checked against FTDI's SHA-256
- uhubctl installed for the watchdog's hub power-cycle
- `./install.sh --check` shows what the Pi has and needs, changes nothing
- ambed: fixes included in the source (ACELP name, clean stop, sticks closed on exit,
  config reload, Restart=on-failure)
- Optional firewall removed
- Dashboard opens under any host name by default (e.g. a DynDNS name); the host-name
  check from 2.3.0 is now opt-in with `AMBED_DASH_HOSTS`

## 2.3.0 (2026-12-14)

- Security hardening: CSP and security headers, DNS-rebinding check, optional login,
  font served locally, 20 s client timeout, systemd sandboxing
- ambed: stream ports only accept audio from the xlxd server that opened the stream;
  server list capped at 32
- Watchdog: USB serials sanitised before use as root

## 2.2.0 (2026-12-14)

- Connected xlxd servers (needs the ambed server-tracking change)
- Watchdog combined into the same package
