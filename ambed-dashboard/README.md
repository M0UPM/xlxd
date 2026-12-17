# ambed-dashboard (with ambed and ambed-watchdog)

Installs ambed itself (built from github.com/m0glj/xlxd), dashboard 2.3.0 for
`ambed.service`, the watchdog, an optional firewall and the ambed patches.

    ambed-dashboard/
      install.sh            installs ambed, the dashboard and the watchdog
      install-ambed.sh      the ambed part: download, build, install ambed.service
      uninstall.sh          removes the dashboard and the watchdog (ambed is not touched)
      ambed_dashboard.py    the dashboard (Python 3 standard library only)
      ambed-dashboard.service / .default
      fonts/                JetBrains Mono (SIL Open Font License, see fonts/OFL.txt)
      watchdog/             the watchdog: script, service, timer, settings, README
      firewall/             optional nftables rules for ambed and the dashboard
      ambed-patches/        source patches for other ambed checkouts (see below)

## Install (on the ambed Pi)

    cd ~ && unzip -o ambed-dashboard.zip && cd ambed-dashboard && sudo ./install.sh

To see first what this Pi has and needs (changes nothing):  `./install.sh --check`

**The one file you may need: the FTDI D2XX driver.** The installer downloads it, or
uses the one in your home folder or this folder. Which one depends on the Pi's system
(`uname -m`):

| `uname -m` | System | File (from https://ftdichip.com/drivers/d2xx-drivers/) |
|---|---|---|
| aarch64 | 64-bit Pi OS / Ubuntu (Pi 3, 4, 5, Zero 2) | `libftd2xx-linux-arm-v8-1.4.36.tgz` |
| armv7l  | 32-bit Pi OS (Pi 2, 3, 4) | `libftd2xx-linux-arm-v7-hf-1.4.36.tgz` |
| armv6l  | Pi 1, Zero (32-bit) | `libftd2xx-linux-arm-v6-hf-1.4.36.tgz` |
| x86_64  | PC / VM | `libftd2xx-linux-x86_64-1.4.36.tgz` |

Not needed at all if the Pi already has it (`ls /usr/local/lib/libftd2xx*`).

This does, in order:

1. **ambed** (`install-ambed.sh`)
   - installs git, build tools and curl if they are missing
   - installs the FTDI D2XX library (libftd2xx) if it isn't there yet: it uses a
     `libftd2xx-linux-<arch>-*.tgz` in your home folder if you have one, otherwise it
     downloads the newest one for this Pi from https://ftdichip.com/drivers/d2xx-drivers/
     (arm-v8 on a 64-bit Pi OS / Ubuntu, arm-v7-hf on 32-bit)
   - stops the kernel's ftdi_sio driver from taking the sticks
     (/etc/modprobe.d/ambed-no-ftdi_sio.conf)
   - downloads the `ambed-dashboard` branch of github.com/m0glj/xlxd to
     /usr/local/src/xlxd-m0glj (or updates it), builds ambed (with the TETRA codec)
   - only if the build worked: stops ambed, installs it to /ambed (the old binary is kept
     as /ambed/ambed.prev), installs ambed.service and starts it, then shows the start-up
     lines from the journal
   - **keeps your /ambed/ambed.ini**. A new one gets `LISTEN_IP=0.0.0.0`
     (change with `--listen-ip`). A changed ambed.service is kept as
     /etc/systemd/system/ambed.service.bak
2. **dashboard** on port 8095
3. **watchdog** (checks ambed every minute), and **uhubctl** with apt if it's missing, so
   the watchdog can power-cycle the USB hub when a stick is stuck

Options:

    sudo ./install.sh --no-ambed          leave ambed as it is (dashboard + watchdog only)
    sudo ./install.sh --no-watchdog       leave out the watchdog
    sudo ./install.sh --listen-ip 192.168.0.35   LISTEN_IP for a new ambed.ini
    sudo ./install.sh --branch brew-tetra        build another branch
    sudo ./install.sh --ftdi ~/libftd2xx-linux-arm-v8-1.4.36.tgz   use this FTDI archive
    ./install.sh --check                  show what this Pi has and needs, change nothing

Rebuild ambed only (e.g. after new commits on GitHub):  `sudo ./install-ambed.sh`
Go back to the previous ambed build:

    sudo cp /ambed/ambed.prev /ambed/ambed && sudo systemctl restart ambed


Reinstalling keeps /ambed/ambed.ini, /etc/default/ambed-dashboard and
/etc/default/ambed-watchdog.

Remove the dashboard and watchdog:  `sudo ./uninstall.sh`  (add `--purge` to remove
their settings as well). ambed itself stays installed.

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

## Security

**Dashboard.** Read-only: it never changes anything on the Pi. It runs as its own
`ambed-dash` user (journal and video groups only), not root, in a systemd sandbox
(read-only system, no privileges, private /tmp, memory and task limits). The page
loads nothing from other sites (the font is served by the dashboard), sends a strict
Content-Security-Policy, refuses to be framed, and escapes everything that comes from
the log. Slow or idle connections are dropped after 20 s.

- **Host names.** It answers to IP addresses, localhost and the Pi's own name. If you
  open it by another name (DNS, Tailscale, a reverse proxy), add that name to
  `AMBED_DASH_HOSTS` in /etc/default/ambed-dashboard; other names get
  "421 unknown host name". This stops a web page on another site from reading the
  dashboard through your browser (DNS rebinding).
- **Login (optional).** Set `AMBED_DASH_USER` and `AMBED_DASH_PASSWORD_SHA256`
  (make the hash with `printf '%s' 'password' | sha256sum`). This is HTTP basic auth over
  plain http: fine on your LAN or Tailscale, but use an https reverse proxy before you
  put the dashboard on the internet. Better still, don't port-forward 8095 at all.
- **Listen address.** `AMBED_DASH_LISTEN=0.0.0.0` answers on every interface. Put the
  Pi's LAN or Tailscale address there to keep it to that network.

**Watchdog.** Runs as root (it has to reset USB devices, unload ftdi_sio and restart
ambed) for a few seconds a minute, killed after 5 minutes if it hangs. Stick serial
numbers and names come from the USB devices themselves, so they are cut down to safe
characters before they are used for file names or in messages.

**ambed.** ambed has no login: anything that can reach UDP 10100 can ask it for
streams, and the stream ports 10101+ used to accept audio from anywhere. On this branch
(and with the patches below) stream ports only take audio from the xlxd server that
opened the stream, and the server list is capped so fake keepalives can't fill memory
or the journal. You should still only let your xlxd server reach these ports:

- on the router, forward UDP 10100–10131 to the Pi only from the xlxd server's address
  if the router can do that;
- and/or use the firewall below on the Pi.

## Firewall (optional)

`firewall/ambed-firewall.nft` lets only your xlxd server(s) reach ambed's UDP ports
(10100–10131) and only your LAN / Tailscale reach the dashboard (TCP 8095). It is a
table of its own that drops packets for those ports only; SSH and every other service
on the Pi are not affected. It is **not** installed by install.sh: check the addresses
in it first (XLX247 = 172.236.8.198; LAN 192.168.0.0/24; Tailscale 100.64.0.0/10).

    sudo apt install -y nftables
    sudo install -m 644 firewall/ambed-firewall.nft /etc/ambed-firewall.nft
    sudo nft -c -f /etc/ambed-firewall.nft          # check
    sudo nft -f /etc/ambed-firewall.nft             # load now
    sudo nft list table inet ambed                  # see it, with packet counters
    # load at every boot:
    sudo install -m 644 firewall/ambed-firewall.service /etc/systemd/system/
    sudo systemctl daemon-reload && sudo systemctl enable --now ambed-firewall

Remove: `sudo systemctl disable --now ambed-firewall` (or `sudo nft delete table inet ambed`).

## ambed-patches

These are patches to ambed's source. You don't need them with install.sh: the
`ambed-dashboard` branch of github.com/m0glj/xlxd that it builds already has all three
(server tracking, stream source check and the fixes). They are for other checkouts of
brew-tetra (10b9578).

- **ambed-server-tracking.patch** logs each xlxd server:
  `Server XLX247 at 172.236.8.198 connected` / `… lost (no keepalive for 30s)` / `… reconnected`.
  At most 32 servers are remembered (the one lost longest ago is forgotten first);
  past that it logs `Server list full …` once. Changes ambed/ccontroller.cpp and .h.
- **ambed-stream-source-check.patch**: a stream port only accepts audio from the address
  of the xlxd server that opened the stream, so nobody else can inject audio into a call.
  Changes ambed/cstream.cpp and .h.
- **ambed-fixes.patch**: TETRA tuning lines say ACELP instead of NONE; bind works before the IP is up;
  sticks closed on exit; clean stop on SIGTERM; config reloaded regularly; Restart=on-failure in the unit.
- **apply-server-tracking.py** makes the same change as ambed-server-tracking.patch, but finds
  each spot by its code. Use it when `git apply` says "patch does not apply".

Each patch applies on its own, in any order.

Build from this branch:

    git clone -b ambed-dashboard https://github.com/m0glj/xlxd.git ~/xlxd-m0glj
    cd ~/xlxd-m0glj/ambed && make clean && make LDFLAGS="-std=c++11 -pthread -L/usr/local/lib"
    sudo systemctl stop ambed && sudo make install && sudo systemctl start ambed

Or patch another brew-tetra checkout:

    cd ~/xlxd
    git apply ~/ambed-dashboard/ambed-patches/ambed-fixes.patch
    git apply ~/ambed-dashboard/ambed-patches/ambed-stream-source-check.patch
    git apply ~/ambed-dashboard/ambed-patches/ambed-server-tracking.patch \
      || python3 ~/ambed-dashboard/ambed-patches/apply-server-tracking.py ~/xlxd
    cd ambed && make clean && make LDFLAGS="-std=c++11 -pthread -L/usr/local/lib"
    sudo systemctl stop ambed && sudo make install && sudo systemctl start ambed
