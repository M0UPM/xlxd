#!/bin/bash
# ambed-watchdog — restarts ambed.service when it is running but not working:
#   * hung at "Initializing vocodecs" (no "AMBEd started and listening" after INIT_TIMEOUT s)
#   * started with fewer vocoder channels than MIN_CHANNELS (e.g. 0 after FT_OpenEx errors)
#   * a stick keeps going unresponsive (>= UNRESP_LIMIT re-opens within UNRESP_WINDOW s)
#   * the service has failed and systemd has stopped retrying
#   * any vocoder stick plugged into USB is not working in ambed: not detected at
#     start-up, failed to open, skipped, held by the kernel's ftdi_sio driver, or a
#     stick ambed was using has dropped off USB
# A stick that is still broken after BAD_AFTER restarts in a row is reported and then
# ignored (so one dead stick doesn't keep interrupting the others) until it works again.
# Before each restart the FTDI sticks are reset so they come back clean.
# At most MAX_RESTARTS restarts per WINDOW seconds, then it gives up and says so.
# ambed-watchdog.timer runs "ambed-watchdog check" every minute.
#
# From the console:
#   ambed-watchdog status     show ambed, the sticks and the watchdog's state (changes nothing)
#   ambed-watchdog check      run one check now and act on it, showing what it does
#   ambed-watchdog test       run one check and only show what it would do
#   ambed-watchdog restart    reset the sticks and restart ambed now, then show how it came up
#   ambed-watchdog restart --power   same, but power-cycle the sticks' USB hub (needs uhubctl)
#   ambed-watchdog clear      forget the restart count and bad-stick history
#   ambed-watchdog --version  show the package version and the installed ambed build
set -u

VERSION=2.4.0            # ambed-dashboard package version (dashboard, watchdog, installer)

UNIT=ambed.service
INIT_TIMEOUT=60          # seconds allowed between start and "listening"
MIN_CHANNELS=1           # restart if fewer vocoder channels than this (set to 12 to insist on every stick)
UNRESP_LIMIT=3           # "unresponsive, trying to re-open" lines ...
UNRESP_WINDOW=600        # ... within this many seconds
MAX_RESTARTS=4           # restarts allowed ...
WINDOW=3600              # ... per this many seconds
USB_RESET=auto           # auto | reset | uhubctl | none
                         #   auto    = port reset first; if the next check still finds a problem, power-cycle
                         #             the sticks' hub with uhubctl (if installed and the hub supports it)
                         #   reset   = USB port reset of each stick only
                         #   uhubctl = always power-cycle the hub
UHUBCTL_LOC=""           # hub to power-cycle; empty = find it automatically from where the sticks are
RESET_TIMEOUT=15         # give up on a single USB reset after this many seconds
REBOOT_LAST_RESORT=0     # 1 = when MAX_RESTARTS is used up and ambed still isn't right, reboot the Pi
REBOOT_MIN_GAP=21600     # ... but never more than once per this many seconds (6 h)
SETTLE=5                 # seconds to let the sticks re-enumerate after a reset
CHECK_STICKS=1           # 1 = check every vocoder stick on USB is working in ambed
STICK_MATCH='USB-3003|USB-3000|DVstick|ThumbDV|DV3000|AMBE'   # USB product names that count as vocoder sticks
BAD_AFTER=3              # give up on a stick after this many restarts in a row didn't fix it
SYSFS_USB=${SYSFS_USB:-/sys/bus/usb/devices}
DRY_RUN=${DRY_RUN:-0}    # 1 = only report what would be done

CONF=${CONF:-/etc/default/ambed-watchdog}
# shellcheck source=/dev/null
[ -r "$CONF" ] && . "$CONF"

# A stick's serial and name come from the USB device itself. Keep only safe characters:
# the serial is used as a file name under $STATE and in patterns, and this runs as root.
serial_of() { tr -cd 'A-Za-z0-9_-' 2>/dev/null < "$1/serial" | cut -c1-32; }
product_of() { tr -cd 'A-Za-z0-9 ._+-' 2>/dev/null < "$1/product" | cut -c1-40; }

STATE=${STATE:-/var/lib/ambed-watchdog}
HIST="$STATE/restarts"
BADDIR="$STATE/sticks"
mkdir -p "$BADDIR" 2>/dev/null
GAVEUP="$STATE/gave-up"
mkdir -p "$STATE"

# Log into the journal attached to ambed.service, so `journalctl -u ambed`
# and the ambed dashboard show it next to ambed's own lines.
log() { # priority(3=err,4=warning,6=info) message
    if [ "$DRY_RUN" = 1 ]; then echo "[$1] $2"; return; fi
    [ -t 1 ] && echo "$( case $1 in 3) echo "ERROR";; 4) echo "WARN ";; *) echo "INFO ";; esac ): $2"
    printf 'MESSAGE=%s\nPRIORITY=%s\nSYSLOG_IDENTIFIER=ambed-watchdog\nOBJECT_SYSTEMD_UNIT=%s\n' \
        "$2" "$1" "$UNIT" | logger --journald 2>/dev/null || logger -t ambed-watchdog -p "daemon.$( [ "$1" = 3 ] && echo err || echo warning )" "$2"
}

dur() { local s=$1; if [ "$s" -ge 3600 ]; then echo "$((s/3600))h $((s%3600/60))m"; elif [ "$s" -ge 60 ]; then echo "$((s/60))m $((s%60))s"; else echo "${s}s"; fi; }

run() { if [ "$DRY_RUN" = 1 ]; then echo "would run: $*"; else "$@"; fi; }

# FTDI devices on USB (any product): sysfs dirs
ftdi_devs() { local d; for d in "$SYSFS_USB"/*; do [ "$(cat "$d/idVendor" 2>/dev/null)" = "0403" ] && echo "$d"; done; }

# make sure no FTDI device is left de-authorised (that makes ambed list it with a blank name)
reauthorise() {
    local d _try
    for d in $(ftdi_devs); do
        [ "$(cat "$d/authorized" 2>/dev/null)" = "0" ] || continue
        for _try in 1 2 3; do
            run sh -c "echo 1 > '$d/authorized'" 2>/dev/null && break
            sleep 2
        done
        [ "$DRY_RUN" = 1 ] || [ "$(cat "$d/authorized" 2>/dev/null)" = "1" ] || log 3 "$(basename "$d") ($(serial_of "$d")) is switched off and would not re-enable — unplug and replug it"
    done
}

# hub location(s) uhubctl can power-cycle that the sticks hang off (deepest controllable hub first)
stick_hubs() {
    [ -n "$UHUBCTL_LOC" ] && { echo "$UHUBCTL_LOC"; return; }
    command -v uhubctl >/dev/null || return
    local hubs d p best paths=""
    hubs=$(timeout 10 uhubctl 2>/dev/null | sed -n 's/^Current status for hub \([0-9.-]*\) .*/\1/p' | sort -u)
    [ -n "$hubs" ] || return
    for d in $(ftdi_devs); do paths="$paths $(basename "$d")"; done
    for p in $paths; do
        best=""
        while [ "${p%.*}" != "$p" ] || [ "${p%-*}" != "$p" ]; do
            p=${p%.*}; [ "$p" = "${p%-*}" ] && break       # walk up 1-1.2.2.2 -> 1-1.2.2 -> 1-1.2 -> 1-1
            grep -qx "$p" <<<"$hubs" && { best=$p; break; }
        done
        [ -n "$best" ] && echo "$best"
    done | sort -u
}

port_reset() {
    local d n=0 node
    for d in $(ftdi_devs); do
        [ "$(cat "$d/authorized" 2>/dev/null)" = "1" ] || continue
        node=$(printf '/dev/bus/usb/%03d/%03d' "$(cat "$d/busnum")" "$(cat "$d/devnum")")
        [ -e "$node" ] || continue
        if [ "$DRY_RUN" = 1 ]; then echo "would reset $node ($(serial_of "$d"))"; n=$((n+1)); continue; fi
        if timeout "$RESET_TIMEOUT" python3 -c 'import fcntl,os,sys; fd=os.open(sys.argv[1],os.O_WRONLY); fcntl.ioctl(fd,21780,0); os.close(fd)' "$node" 2>/dev/null; then
            n=$((n+1))
        else
            log 4 "USB reset of $(serial_of "$d") at $(basename "$d") failed or timed out"
        fi
    done
    [ "$n" -eq 0 ] && log 4 "no FTDI devices found on USB to reset"
    return 0
}

power_cycle() { # -> 0 if at least one hub was cycled
    local loc done=1
    for loc in $(stick_hubs); do
        log 6 "Power-cycling USB hub $loc"
        if run timeout 30 uhubctl -l "$loc" -a cycle -d 3 >/dev/null 2>&1; then done=0
        else log 4 "uhubctl could not power-cycle hub $loc"; fi
    done
    return "$done"
}

usb_reset() { # [escalate]  — escalate=1 means a gentler reset already failed to fix it
    local mode=$USB_RESET escalate=${1:-0}
    [ "$mode" = sysfs ] && mode=auto
    case "$mode" in
        auto)
            if [ "$escalate" = 1 ] && power_cycle; then :; else
                [ "$escalate" = 1 ] && log 4 "No hub uhubctl can power-cycle (install uhubctl, or set UHUBCTL_LOC) — using a port reset again"
                port_reset
            fi ;;
        uhubctl) power_cycle || { log 4 "uhubctl power cycle not possible — using a port reset"; port_reset; } ;;
        reset)   port_reset ;;
        none)    ;;
    esac
    sleep "$SETTLE"
    reauthorise
    # re-enumeration can make the kernel's ftdi_sio grab the sticks again
    run /sbin/rmmod ftdi_sio 2>/dev/null || true
}

restart_ambed() { # reason [serial ...]  — serials of the sticks this restart is meant to fix
    local now cnt reason=$1; shift
    now=$(date +%s)
    # keep only restarts inside the window
    if [ -f "$HIST" ]; then awk -v c=$((now - WINDOW)) '$1 >= c' "$HIST" > "$HIST.tmp" && mv "$HIST.tmp" "$HIST"; fi
    cnt=$( [ -f "$HIST" ] && wc -l < "$HIST" || echo 0 )
    if [ "$cnt" -ge "$MAX_RESTARTS" ]; then
        if [ "$REBOOT_LAST_RESORT" = 1 ]; then
            local last; last=$(tr -cd "0-9" 2>/dev/null < "$STATE/last-reboot"); last=${last:-0}
            if [ $((now - last)) -ge "$REBOOT_MIN_GAP" ]; then
                log 3 "Rebooting the Pi: $cnt restarts in the last $((WINDOW/60)) min did not fix ambed ($reason)"
                [ "$DRY_RUN" = 1 ] || { echo "$now" > "$STATE/last-reboot"; rm -f "$HIST"; }
                run systemctl reboot
                return
            fi
        fi
        if [ ! -f "$GAVEUP" ]; then
            log 3 "Not restarting ambed: already restarted $cnt times in the last $((WINDOW/60)) min. Last problem: $reason. Check the sticks / USB by hand."
            [ "$DRY_RUN" = 1 ] || touch "$GAVEUP"
        fi
        return
    fi
    rm -f "$GAVEUP"
    # a restart within the last 10 minutes didn't fix it: use the stronger reset this time
    local escalate=0
    local lastr; lastr=$(tail -1 "$HIST" 2>/dev/null | tr -cd '0-9')
    [ -n "$lastr" ] && [ $((now - lastr)) -le 600 ] && escalate=1
    log 4 "Restarting ambed$( [ "$escalate" = 1 ] && echo ' (with a stronger USB reset)'): $reason"
    local ser; for ser in "$@"; do
        [ "$DRY_RUN" = 1 ] || echo $(( $(tr -cd '0-9' 2>/dev/null < "$BADDIR/$ser") + 0 + 1 )) > "$BADDIR/$ser"
    done
    run systemctl stop "$UNIT"
    # whatever happens during the reset (error, hang, Ctrl-C), ambed gets started again
    [ "$DRY_RUN" = 1 ] || trap 'systemctl start "$UNIT"' EXIT INT TERM
    usb_reset "$escalate"
    run systemctl start "$UNIT"
    trap - EXIT INT TERM
    [ "$DRY_RUN" = 1 ] || echo "$now" >> "$HIST"
    log 6 "ambed restarted by watchdog (restart $((cnt+1)) of max $MAX_RESTARTS per $((WINDOW/60)) min)"
}

# ---------------------------------------------------------------- sticks
# vocoder sticks on USB now: "serial|product|driver" (driver = kernel driver bound to it, if any)
usb_sticks() {
    local d prod ser drv i
    for d in "$SYSFS_USB"/*; do
        [ "$(cat "$d/idVendor" 2>/dev/null)" = "0403" ] || continue
        prod=$(product_of "$d"); ser=$(serial_of "$d")
        [ -n "$ser" ] || continue
        grep -Eq "$STICK_MATCH" <<<"$prod" || continue
        drv=""
        for i in "$d":*; do [ -L "$i/driver" ] && drv=$(basename "$(readlink "$i/driver")"); done
        echo "$ser|$prod|$drv"
    done
}

# what ambed did with each stick during this run's start-up: "serial status detail"
# status: ok | failed | skipped   (detected-but-never-opened = skipped)
ambed_sticks() {
    awk '
      /AMBEd started and listening/ { done=1 }
      done { next }
      /^Description : .* Serial : / { s=$NF; gsub(/[^A-Za-z0-9_-]/,"",s); s=substr(s,1,32); if (s=="") next; seen[s]=1; order[++n]=s }
      /^Opening .*:[^ ]+ device/ { split($2,a,":"); cur=a[length(a)]; gsub(/[^A-Za-z0-9_-]/,"",cur); cur=substr(cur,1,32) }
      /^ReadDeviceVersion/ && cur!="" { st[cur]="ok"; cur="" }
      /^FTDI function .* error/ && cur!="" { st[cur]="failed"; why[cur]=$3" error "$5; cur="" }
      END { for (i=1;i<=n;i++) { s=order[i]; print s, (s in st ? st[s] : "skipped"), (s in why ? why[s] : "-") } }
    ' <<<"$1"
}

stick_problems() { # sets PROBLEMS (text) and PSERIALS (serials) from journal lines in $1
    PROBLEMS=""; PSERIALS=""
    local usb amb line ser prod drv st why bad
    usb=$(usb_sticks); amb=$(ambed_sticks "$1")
    add() { # serial text
        bad=$(tr -cd "0-9" 2>/dev/null < "$BADDIR/$1"); bad=${bad:-0}
        if [ "$bad" -ge "$BAD_AFTER" ]; then
            if [ ! -f "$BADDIR/$1.reported" ]; then
                log 3 "Stick $1 is still not working after $bad restarts ($2) — leaving it alone. Check or replace it; the watchdog will pick it up again once it works."
                [ "$DRY_RUN" = 1 ] || touch "$BADDIR/$1.reported"
            fi
            return
        fi
        PROBLEMS="${PROBLEMS:+$PROBLEMS; }$2"; PSERIALS="$PSERIALS $1"
    }
    while IFS='|' read -r ser prod drv; do
        [ -n "$ser" ] || continue
        line=$(grep -E "^$ser " <<<"$amb")
        st=$(awk '{print $2}' <<<"$line"); why=$(cut -d' ' -f3- <<<"$line")
        if [ "$drv" = "ftdi_sio" ]; then add "$ser" "$ser ($prod) is held by the kernel ftdi_sio driver"
        elif [ -z "$line" ]; then add "$ser" "$ser ($prod) is plugged in but ambed didn't detect it"
        elif [ "$st" = failed ]; then add "$ser" "$ser ($prod) failed to open ($why)"
        elif [ "$st" = skipped ]; then add "$ser" "$ser ($prod) was detected but not opened"
        else # working: clear any failure history
            [ "$DRY_RUN" = 1 ] || rm -f "$BADDIR/$ser" "$BADDIR/$ser.reported"
        fi
    done <<<"$usb"
    # sticks ambed listed without a name/serial: it could see them but not read them
    local blank; blank=$(grep -cE '^Description :\s*Serial :\s*$' <<<"$1")
    [ "$blank" -gt 0 ] && { PROBLEMS="${PROBLEMS:+$PROBLEMS; }ambed found $blank stick(s) it could not read (blank name/serial)"; }
    # FTDI devices left switched off (authorized=0)
    local d off=0; for d in $(ftdi_devs); do [ "$(cat "$d/authorized" 2>/dev/null)" = "0" ] && off=$((off+1)); done
    [ "$off" -gt 0 ] && { PROBLEMS="${PROBLEMS:+$PROBLEMS; }$off FTDI device(s) switched off on USB"; }
    # sticks ambed opened that are no longer on USB
    while read -r ser st why; do
        [ "$st" = ok ] || continue
        grep -q "^$ser|" <<<"$usb" || add "$ser" "$ser has dropped off USB (it was working at start-up)"
    done <<<"$amb"
}

# ---------------------------------------------------------------- checks
load_run() { # sets STATE_, INV, UP, LINES for the current run
    STATE_=$(systemctl show -p ActiveState --value "$UNIT")
    INV=$(systemctl show -p InvocationID --value "$UNIT")
    local mono; mono=$(systemctl show -p ExecMainStartTimestampMonotonic --value "$UNIT" | tr -cd '0-9')
    UP=$(( $(cut -d. -f1 /proc/uptime) - ${mono:-0} / 1000000 ))
    MAINPID=$(systemctl show -p MainPID --value "$UNIT" | tr -cd '0-9')
    LINES=""
    { [ -n "$INV" ] || [ "${MAINPID:-0}" != 0 ]; } && LINES=$(log_this_run)
}
log_this_run() {
    # match ambed's own lines by unit + main PID: reliable straight after a restart, unlike the invocation ID
    if [ "${MAINPID:-0}" != 0 ]; then
        journalctl -q --no-pager -o cat "_SYSTEMD_UNIT=$UNIT" "_PID=$MAINPID" "$@" 2>/dev/null
    else
        journalctl -q --no-pager -o cat "_SYSTEMD_INVOCATION_ID=$INV" "$@" 2>/dev/null
    fi
}
say() { [ -t 1 ] && echo "$*"; }

do_check() {
    load_run
    case "$STATE_" in
        activating|deactivating|reloading) say "ambed is $STATE_ — nothing to do"; return ;;
        inactive) say "ambed is stopped (on purpose?) — leaving it alone. Start it with: systemctl start ambed"; return ;;
        failed)   restart_ambed "service is in failed state (systemd stopped retrying)"; return ;;
        active)   ;;
        *)        say "ambed state: $STATE_ — nothing to do"; return ;;
    esac
    { [ -n "$INV" ] || [ "${MAINPID:-0}" != 0 ]; } || return

    if ! grep -q "AMBEd started and listening" <<<"$LINES"; then
        if [ "$UP" -ge "$INIT_TIMEOUT" ]; then
            local last; last=$(grep -v '^\s*$' <<<"$LINES" | tail -1)
            restart_ambed "no 'listening' after $(dur "$UP") — hung at start-up (last line: ${last:-none})"
        else
            say "ambed is still starting ($(dur "$UP")) — will look again next check"
        fi
        return
    fi

    local ch; ch=$(grep -oE '([0-9]+) channels availables?' <<<"$LINES" | tail -1 | grep -oE '^[0-9]+')
    if [ -n "$ch" ] && [ "$ch" -lt "$MIN_CHANNELS" ]; then
        restart_ambed "running with only $ch vocoder channel(s) (want at least $MIN_CHANNELS)"
        return
    fi

    if [ "$CHECK_STICKS" = 1 ]; then
        stick_problems "$LINES"
        if [ -n "$PROBLEMS" ]; then
            # shellcheck disable=SC2086
            restart_ambed "$PROBLEMS" $PSERIALS
            return
        fi
    fi

    local since unresp
    since=$(( $(date +%s) - UNRESP_WINDOW ))
    unresp=$(log_this_run --since "@$since" | grep -c "is unresponsive, trying to re-open")
    if [ "$unresp" -ge "$UNRESP_LIMIT" ]; then
        restart_ambed "$unresp device re-opens in the last $((UNRESP_WINDOW/60)) min"
        return
    fi

    # xlxd servers: with ambed-server-tracking.patch ambed logs "Server X at IP connected".
    # No server for 2 min after start is worth a warning (not a restart: that can't fix it).
    if [ "$UP" -ge 120 ] && ambed_tracks_servers && ! grep -q '^Server .* connected' <<<"$LINES"; then
        if [ ! -f "$STATE/noserver.$MAINPID" ]; then
            log 4 "No xlxd server has connected to ambed in the $(dur "$UP") since it started — check xlxd's transcoder address and the UDP 10100-10106 port forward"
            [ "$DRY_RUN" = 1 ] || { rm -f "$STATE"/noserver.* 2>/dev/null; touch "$STATE/noserver.$MAINPID"; }
        fi
    fi

    # healthy: clear the gave-up marker so a later problem is reported again
    [ "$DRY_RUN" = 1 ] || rm -f "$GAVEUP"
    say "OK: ambed is running normally — ${ch:-?} channels, all sticks working"
}

# does the running ambed binary log server connections (ambed-server-tracking.patch)?
ambed_tracks_servers() {
    local bin; bin=$(readlink -f "/proc/${MAINPID:-0}/exe" 2>/dev/null)
    [ -n "$bin" ] || bin=${AMBED_BIN:-/ambed/ambed}
    grep -aq "no keepalive for" "$bin" 2>/dev/null
}

do_status() {
    load_run
    local pid ch listen restarts now
    pid=$(systemctl show -p MainPID --value "$UNIT" | tr -cd '0-9'); now=$(date +%s)
    ch=$(grep -oE '([0-9]+) channels availables?' <<<"$LINES" | tail -1 | grep -oE '^[0-9]+')
    listen=$(grep -oE 'listening on [0-9.:]+' <<<"$LINES" | tail -1)
    echo "ambed.service : $STATE_$( [ "$STATE_" = active ] && echo ", up $(dur "$UP"), pid $pid")"
    [ -r /ambed/BUILD ] && echo "ambed build   : $(sed -n 's/^commit=//p' /ambed/BUILD) ($(sed -n 's/^branch=//p' /ambed/BUILD), $(sed -n 's/^built=//p' /ambed/BUILD))"
    if [ "$STATE_" = active ]; then
        if [ -n "$listen" ]; then echo "start-up      : $listen · ${ch:-?} vocoder channels"
        else echo "start-up      : NOT listening yet — $(grep -v '^\s*$' <<<"$LINES" | tail -1)"; fi
    fi
    echo
    printf '%-10s %-12s %-7s %-9s %-8s %s\n' SERIAL PRODUCT "ON USB" DRIVER AMBED FAILS
    local amb usb ser prod drv st why f seen=""
    amb=$(ambed_sticks "$LINES"); usb=$(usb_sticks)
    while IFS='|' read -r ser prod drv; do
        [ -n "$ser" ] || continue
        st=$(grep -E "^$ser " <<<"$amb" | awk '{print $2}'); f=$(tr -cd '0-9' 2>/dev/null < "$BADDIR/$ser"); f=${f:-0}
        printf '%-10s %-12s %-7s %-9s %-8s %s%s\n' "$ser" "$prod" yes "${drv:--}" "${st:-not seen}" "$f" "$( [ -f "$BADDIR/$ser.reported" ] && echo ' (given up)')"
        seen="$seen $ser"
    done <<<"$usb"
    while read -r ser st why; do
        [ -n "$ser" ] || continue
        case " $seen " in *" $ser "*) continue ;; esac
        printf '%-10s %-12s %-7s %-9s %-8s %s\n' "$ser" "-" NO "-" "$st" "$(tr -cd '0-9' 2>/dev/null < "$BADDIR/$ser" || true)"
    done <<<"$amb"
    [ -z "$usb$amb" ] && echo "(no vocoder sticks found)"
    local d; for d in $(ftdi_devs); do
        [ "$(cat "$d/authorized" 2>/dev/null)" = "0" ] && echo "!! $(basename "$d") ($(serial_of "$d")) is SWITCHED OFF on USB (authorized=0)"
    done
    local nb; nb=$(grep -cE '^Description :\s*Serial :\s*$' <<<"$LINES")
    [ "$nb" -gt 0 ] && echo "!! ambed listed $nb stick(s) with a blank name/serial — it could not read them"
    echo "(DRIVER usbfs = claimed by ambed through the FTDI library, which is normal; ftdi_sio = taken by the kernel, which is bad)"
    echo
    echo "xlxd servers   :"
    if ambed_tracks_servers; then
        local srv; srv=$(grep -E '^Server .* (connected|reconnected|lost)' <<<"$LINES" | awk '{k=$2" at "$4; s[k]=$NF; if($NF ~ /keepalive|30s\)/) s[k]="LOST"} END{for(k in s) print "  " k "  " (s[k]=="LOST"?"LOST":"connected")}')
        if [ -n "$srv" ]; then echo "$srv"; else echo "  none connected since ambed started"; fi
    else
        grep -oE 'Stream Open from [A-Z0-9-]+ +at [0-9.]+' <<<"$LINES" | awk '{print "  " $4 " at " $6}' | sort -u | sed 's/$/  (sent streams; this ambed build does not log connections)/'
        grep -q 'Stream Open from' <<<"$LINES" || echo "  (no streams yet; this ambed build does not log connections)"
    fi
    echo
    restarts=0; [ -f "$HIST" ] && restarts=$(awk -v c=$((now - WINDOW)) '$1 >= c' "$HIST" | wc -l)
    echo "watchdog      : $restarts restart(s) in the last $((WINDOW/60)) min (max $MAX_RESTARTS)$( [ -f "$GAVEUP" ] && echo ' — GIVEN UP, run: ambed-watchdog clear')"
    if [ "$(systemctl is-active ambed-watchdog.timer 2>/dev/null)" = active ]; then
        echo "next check    : $(systemctl list-timers ambed-watchdog.timer --no-pager --no-legend 2>/dev/null | awk 'NF{print $1,$2,$3,$4; exit}') (every minute)"
    else
        echo "next check    : timer not running — systemctl enable --now ambed-watchdog.timer"
    fi
    local hubs; hubs=$(stick_hubs | tr '\n' ' ')
    echo "power cycle   : $( if [ -n "$hubs" ]; then echo "possible via uhubctl on hub $hubs"; elif command -v uhubctl >/dev/null; then echo "uhubctl found no hub it can switch above the sticks"; else echo "not available (apt install uhubctl)"; fi)"
    echo "settings      : INIT_TIMEOUT=$INIT_TIMEOUT MIN_CHANNELS=$MIN_CHANNELS CHECK_STICKS=$CHECK_STICKS USB_RESET=$USB_RESET REBOOT_LAST_RESORT=$REBOOT_LAST_RESORT"
}

do_restart() {
    [ "$(id -u)" = 0 ] || { echo "run as root (sudo ambed-watchdog restart)"; exit 1; }
    local esc=0; [ "${2:-}" = "--power" ] && esc=1
    log 4 "Manual restart from the console: resetting the sticks$( [ $esc = 1 ] && echo ' (power cycle)') and restarting ambed"
    systemctl stop "$UNIT"
    trap 'systemctl start "$UNIT"' EXIT INT TERM
    USB_RESET=$( [ $esc = 1 ] && echo auto || echo "$USB_RESET" ) usb_reset "$esc"
    systemctl start "$UNIT"
    trap - EXIT INT TERM
    echo "waiting for ambed to come up (up to ${INIT_TIMEOUT}s)..."
    local i
    for i in $(seq 1 "$INIT_TIMEOUT"); do
        sleep 1; load_run
        grep -q "AMBEd started and listening" <<<"$LINES" && break
        [ "$STATE_" = failed ] && break
    done
    grep -E "Detected|Serial :|ReadDeviceVersion|FTDI function|channels available|listening|Error" <<<"$LINES" | sed 's/^/  /'
    if grep -q "AMBEd started and listening" <<<"$LINES"; then
        echo "ambed is up after ${i}s — $(grep -oE '[0-9]+ channels available' <<<"$LINES" | tail -1)"
        grep -qE '^Description :\s*Serial :\s*$' <<<"$LINES" && echo "WARNING: some sticks were listed with a blank name/serial — run: ambed-watchdog status"
    else
        echo "ambed did NOT come up within ${INIT_TIMEOUT}s (state: $STATE_). Last lines:"; journalctl -u "$UNIT" -n 8 --no-pager -o cat | sed 's/^/  /'
    fi
}

do_clear() {
    [ "$(id -u)" = 0 ] || { echo "run as root (sudo ambed-watchdog clear)"; exit 1; }
    rm -f "$HIST" "$GAVEUP" "$BADDIR"/* 2>/dev/null
    echo "restart count and bad-stick history cleared"
}

case "${1:-help}" in
    check)   do_check ;;
    test|dry-run|--dry-run) DRY_RUN=1; do_check ;;
    status)  do_status ;;
    restart) do_restart "$@" ;;
    clear)   do_clear ;;
    -V|--version|version)
        echo "ambed-watchdog $VERSION"
        [ -r /ambed/BUILD ] && sed -n 's/^\(commit\|branch\|built\)=/ambed build \1: /p' /ambed/BUILD
        ;;
    -h|--help|help) awk '/^# From the console:/{on=1} on&&!/^#/{exit} on{sub(/^# ?/,""); print}' "$0" ;;
    *) echo "usage: ambed-watchdog [status|check|test|restart|clear|--version]"; exit 2 ;;
esac
exit 0
