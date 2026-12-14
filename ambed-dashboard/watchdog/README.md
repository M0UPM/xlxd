# ambed-watchdog

Checks ambed.service every minute and restarts it when it is running but not working:

- hung at "Initializing vocodecs" for more than INIT_TIMEOUT seconds (default 60)
- started with fewer vocoder channels than MIN_CHANNELS (default 1, so 0 channels triggers it)
- any vocoder stick on USB is not working in ambed: plugged in but not detected at
  start-up, failed to open (FT_OpenEx …), detected but skipped, held by the kernel's
  ftdi_sio driver, or a stick ambed was using has dropped off USB
- a stick went "unresponsive, trying to re-open" UNRESP_LIMIT times in UNRESP_WINDOW seconds (3 in 10 min)
- the service is in the failed state and systemd has stopped retrying

Before restarting it resets the FTDI sticks, switches back on any FTDI device left disabled
and unloads ftdi_sio again. The reset steps up when the first one doesn't work:
1. USB port reset of each stick (each reset limited to RESET_TIMEOUT seconds)
2. if the next check still finds a problem: power-cycle the USB hub the sticks hang off
   (uhubctl — install with: sudo apt install uhubctl; the hub is found automatically)
3. optional, off by default: REBOOT_LAST_RESORT=1 reboots the Pi when the restart limit is used up
ambed is always started again, even if a reset fails or you press Ctrl-C during it. Limits:
- at most MAX_RESTARTS restarts per WINDOW (4 per hour), then it logs that it has given up
- a stick still broken after BAD_AFTER restarts in a row (3) is reported and then ignored,
  so one dead stick doesn't keep interrupting the working ones; it is checked again once it works
- a service you stopped on purpose (systemctl stop ambed) is left stopped

## From the console

    sudo ambed-watchdog status     ambed, every stick (on USB? driver? opened? failures) and the watchdog's state
    sudo ambed-watchdog check      run one check now and act on it, showing each step
    sudo ambed-watchdog test       run one check and only show what it would do
    sudo ambed-watchdog restart    reset the sticks and restart ambed now, then show how it came up
    sudo ambed-watchdog restart --power   same, but power-cycle the sticks' USB hub
    sudo ambed-watchdog clear      forget the restart count and bad-stick history
    ambed-watchdog help

## Files

    Install:   sudo ./install.sh  (from the ambed-dashboard folder; installs this too)
    Settings:  /etc/default/ambed-watchdog (read on every check)
    Log:       journalctl -u ambed -t ambed-watchdog   (also in the ambed dashboard's Events)
    Remove:    sudo ./uninstall.sh  (from the ambed-dashboard folder; removes the dashboard too)

## xlxd servers

With ambed-server-tracking.patch, ambed logs each xlxd server that connects or stops sending
keepalives. `ambed-watchdog status` lists them, and a check logs a one-off warning when an
ambed with the patch has been up 2 minutes with no server connected (no restart: that can't fix it).
