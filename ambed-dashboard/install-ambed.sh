#!/bin/sh
# Builds ambed from github.com/m0glj/xlxd and installs it as ambed.service.
# Normally run by install.sh; can be run on its own:
#
#   sudo ./install-ambed.sh [--branch B] [--repo URL] [--src DIR] [--listen-ip IP] [--ftdi FILE.tgz]
#
#   --branch B        branch to build                 (default: ambed-dashboard)
#   --repo URL        git repository                  (default: https://github.com/m0glj/xlxd.git)
#   --src DIR         where the source is kept        (default: /usr/local/src/xlxd-m0glj)
#   --listen-ip IP    LISTEN_IP for a NEW /ambed/ambed.ini (default 0.0.0.0);
#                     an existing ambed.ini is never changed
#   --check           only show what this Pi has and what it needs (e.g. which FTDI file)
#   --ftdi FILE.tgz   FTDI D2XX driver archive to use; without it, and if libftd2xx is not
#                     installed yet, the right 1.4.36 build is downloaded and checked
#
# Keeps: /ambed/ambed.ini (your settings). The previous binary is kept as /ambed/ambed.prev
# and a changed ambed.service as /etc/systemd/system/ambed.service.bak.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)     # this package's folder (VERSION lives here)
REPO=https://github.com/m0glj/xlxd.git
BRANCH=ambed-dashboard
SRC=/usr/local/src/xlxd-m0glj
LISTEN_IP=0.0.0.0
FTDI_TGZ=
CHECK=0

while [ $# -gt 0 ]; do
    case "$1" in
        --branch)    BRANCH=$2; shift 2 ;;
        --repo)      REPO=$2; shift 2 ;;
        --src)       SRC=$2; shift 2 ;;
        --listen-ip) LISTEN_IP=$2; shift 2 ;;
        --ftdi)      FTDI_TGZ=$2; shift 2 ;;
        --check)     CHECK=1; shift ;;
        -h|--help)   sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $1 (see --help)"; exit 1 ;;
    esac
done

say()  { printf '  %s\n' "$*"; }

# The FTDI D2XX driver for the hardware ambed runs on: FTDI's build name, the exact
# download and its SHA-256 (checked against what FTDI publishes, 1.4.36, Sept 2026).
FTDI_VER=1.4.36
FTDI_BASE=https://ftdichip.com/wp-content/uploads/2026/09
FTDI_PAGE=https://ftdichip.com/drivers/d2xx-drivers/
case "$(uname -m)" in
    aarch64|arm64) arch=arm-v8                     # 64-bit Pi OS / Ubuntu: Pi 3, 4, 5, Zero 2
                   FTDI_SHA=868e80b1dffccb6ec82faacf4575e80c71309f630b4db106c736c642beb9512f ;;
    armv7l|armv7*) arch=arm-v7-hf                  # 32-bit Pi OS: Pi 2, 3, 4
                   FTDI_SHA=49790361b78147c2365f4ef59397cc24adb272d15bf0aabbb1c025f402e7bcc6 ;;
    armv6l)        arch=arm-v6-hf                  # Pi 1, Zero (32-bit)
                   FTDI_SHA=8ceb6bb701480d35eb4d118e08616ddbfeef4d821d32408bdbdb6a94bb9b5182 ;;
    x86_64|amd64)  arch=x86_64                     # PC / VM
                   FTDI_SHA=fa389c6f631091f9721f5303fea88863f4eec77a0dd9affac6e0be1fc7924ab1 ;;
    *)             arch=""; FTDI_SHA="" ;;
esac
FTDI_FILE="libftd2xx-linux-$arch-$FTDI_VER.tgz"
FTDI_URL="$FTDI_BASE/$FTDI_FILE"
sha_ok() { [ -n "$FTDI_SHA" ] && [ "$(sha256sum "$1" 2>/dev/null | cut -d' ' -f1)" = "$FTDI_SHA" ]; }
have_ftdi() { [ -e /usr/local/lib/libftd2xx.so ] || ldconfig -p 2>/dev/null | grep -q 'libftd2xx\.so '; }

# shellcheck disable=SC2015,SC1091  # say() always succeeds; os-release is optional
if [ "$CHECK" = 1 ]; then
    echo "This Pi: $(tr -d '\0' 2>/dev/null < /proc/device-tree/model || uname -n), $(uname -m), $(. /etc/os-release 2>/dev/null; echo "${PRETTY_NAME:-Linux}")"
    if have_ftdi; then
        say "FTDI D2XX library : installed ($(find /usr/local/lib -maxdepth 1 -name 'libftd2xx.so.*' 2>/dev/null | head -1 | sed 's#.*/##'))"
    else
        if [ -n "$arch" ]; then
            say "FTDI D2XX library : NOT installed. This Pi ($(uname -m)) needs:"
            say "                    $FTDI_FILE"
            say "                    $FTDI_URL"
            say "                    The installer downloads and checks it; or put it in ~ or in this folder."
        else
            say "FTDI D2XX library : NOT installed, and FTDI has no build here for $(uname -m)"
        fi
    fi
    for c in git make g++ curl uhubctl; do
        command -v "$c" >/dev/null 2>&1 && say "$(printf '%-18s' "$c") : ok" || say "$(printf '%-18s' "$c") : missing (the installer adds it with apt)"
    done
    [ -f /etc/modprobe.d/ambed-no-ftdi_sio.conf ] && say "ftdi_sio blacklist : in place" || say "ftdi_sio blacklist : not yet (the installer adds it)"
    lsmod 2>/dev/null | grep -q '^ftdi_sio ' && say "ftdi_sio           : LOADED now (the installer unloads it)"
    [ -x /ambed/ambed ] && say "ambed              : installed in /ambed" || say "ambed              : not installed yet"
    [ -f /ambed/ambed.ini ] && say "ambed.ini          : $(grep -m1 '^LISTEN_IP=' /ambed/ambed.ini) (kept)" || say "ambed.ini          : will be created with LISTEN_IP=$LISTEN_IP"
    systemctl is-active --quiet ambed 2>/dev/null && say "ambed.service      : running" || say "ambed.service      : not running"
    [ -d "$SRC/.git" ] && say "source             : $SRC ($(git -C "$SRC" log -1 --format=%h 2>/dev/null))" || say "source             : will be downloaded to $SRC"
    git ls-remote --exit-code "$REPO" "refs/heads/$BRANCH" >/dev/null 2>&1 && say "GitHub             : $REPO ($BRANCH) reachable" || say "GitHub             : can't reach $REPO ($BRANCH)"
    exit 0
fi

[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
fail() { printf '\nSTOPPED: %s\n' "$*" >&2; exit 1; }

case "$BRANCH" in *[!A-Za-z0-9._/-]*|-*|"") fail "bad branch name: $BRANCH" ;; esac
case "$LISTEN_IP" in *[!0-9.]*|"") fail "--listen-ip must be an IPv4 address, e.g. 0.0.0.0" ;; esac

# ------------------------------------------------------------------ build tools
need=""
command -v curl >/dev/null 2>&1 || need="$need curl"
command -v git  >/dev/null 2>&1 || need="$need git"
command -v make >/dev/null 2>&1 || need="$need make"
command -v g++  >/dev/null 2>&1 || need="$need g++"
command -v gcc  >/dev/null 2>&1 || need="$need gcc"
if [ -n "$need" ]; then
    say "installing build tools:$need"
    command -v apt-get >/dev/null 2>&1 || fail "please install:$need"
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq git build-essential ca-certificates curl >/dev/null \
        || { apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq git build-essential ca-certificates curl >/dev/null; } \
        || fail "could not install git / build-essential"
fi

# ------------------------------------------------------------------ FTDI D2XX library
if have_ftdi; then
    say "FTDI D2XX library: installed ($(find /usr/local/lib -maxdepth 1 -name 'libftd2xx.so.*' 2>/dev/null | head -1 | sed 's#.*/##'))"
else
    [ -n "$arch" ] || fail "FTDI has no D2XX driver for this processor ($(uname -m)); ambed can't run here.
  (Supported: aarch64 / armv7l / armv6l Raspberry Pi, x86_64.)"
    say "FTDI D2XX library not installed; this Pi ($(uname -m)) needs $FTDI_FILE"
    tmp=$(mktemp -d)
    # 1. a file you gave with --ftdi, or this exact file already in this folder or your home
    if [ -z "$FTDI_TGZ" ]; then
        home=$(getent passwd "${SUDO_USER:-root}" | cut -d: -f6)
        for d in . .. "$home" "$home/Downloads" /root; do
            [ -f "$d/$FTDI_FILE" ] && { FTDI_TGZ=$d/$FTDI_FILE; break; }
        done
        if [ -n "$FTDI_TGZ" ] && ! sha_ok "$FTDI_TGZ"; then
            say "$FTDI_TGZ is not FTDI's original $FTDI_FILE (checksum differs); downloading a fresh copy"
            FTDI_TGZ=""
        fi
    fi
    # 2. otherwise download exactly that file from FTDI and check it
    if [ -z "$FTDI_TGZ" ]; then
        say "downloading $FTDI_URL"
        if curl -fsSL -m 120 -A "Mozilla/5.0 ambed-installer" -o "$tmp/$FTDI_FILE" "$FTDI_URL" && sha_ok "$tmp/$FTDI_FILE"; then
            FTDI_TGZ=$tmp/$FTDI_FILE
            say "download checked (SHA-256 matches FTDI's $FTDI_VER release)"
        else
            say "download failed, or it isn't FTDI's file (checksum differs)"
        fi
    fi
    { [ -n "$FTDI_TGZ" ] && [ -f "$FTDI_TGZ" ]; } || { rm -rf "$tmp"; fail "the FTDI D2XX library (libftd2xx) is not installed and could not be downloaded.
  This Pi ($(uname -m)) needs:  $FTDI_FILE
  Download it on any computer:   $FTDI_URL
  (FTDI's page: $FTDI_PAGE)
  put it in your home folder or this folder and run the installer again."; }
    say "installing FTDI D2XX library from $(basename "$FTDI_TGZ")"
    mkdir -p "$tmp/x"
    tar -xzf "$FTDI_TGZ" -C "$tmp/x" || { rm -rf "$tmp"; fail "could not unpack $FTDI_TGZ"; }
    # FTDI's packages differ: older ones ship libftd2xx.so.X.Y.Z as the file, 1.4.36 ships
    # libftd2xx.so as the file with libftd2xx.so.1.4.36 linking to it. Take whichever is real.
    so=$(find "$tmp/x" -name 'libftd2xx.so*' \( -type f -o -type l \) | head -1)
    [ -n "$so" ] || { rm -rf "$tmp"; fail "no libftd2xx.so inside $FTDI_TGZ"; }
    real=$(readlink -f "$so")
    [ -f "$real" ] || { rm -rf "$tmp"; fail "libftd2xx.so inside $FTDI_TGZ is a broken link"; }
    ver=$(find "$tmp/x" -name 'libftd2xx.so.[0-9]*' | sed -n 's#.*/libftd2xx\.so\.##p' | head -1)
    [ -n "$ver" ] || ver=$(basename "$FTDI_TGZ" | sed -n 's/.*-\([0-9][0-9.]*[0-9]\)\.tgz$/\1/p')
    [ -n "$ver" ] || ver=0
    install -m 755 "$real" "/usr/local/lib/libftd2xx.so.$ver"
    ln -sf "libftd2xx.so.$ver" /usr/local/lib/libftd2xx.so
    for h in ftd2xx.h WinTypes.h; do
        f=$(find "$tmp/x" -name "$h" | head -1); [ -n "$f" ] && install -m 644 "$f" /usr/local/include/
    done
    rm -rf "$tmp"
    ldconfig
    have_ftdi || fail "libftd2xx still not found after installing it"
fi

# ------------------------------------------------------------------ keep ftdi_sio off the sticks
if [ ! -f /etc/modprobe.d/ambed-no-ftdi_sio.conf ]; then
    say "stopping the kernel's ftdi_sio driver from taking the sticks"
    mkdir -p /etc/modprobe.d
    printf '# ambed uses the FTDI D2XX library; the serial driver must not claim the sticks\nblacklist ftdi_sio\n' \
        > /etc/modprobe.d/ambed-no-ftdi_sio.conf
    command -v update-initramfs >/dev/null 2>&1 && [ -d /etc/initramfs-tools ] && \
        { say "updating initramfs (can take a minute)"; update-initramfs -u >/dev/null 2>&1 || true; }
fi
lsmod 2>/dev/null | grep -q '^ftdi_sio ' && { rmmod ftdi_sio 2>/dev/null || true; }

# ------------------------------------------------------------------ source
if [ -d "$SRC/.git" ]; then
    say "updating $SRC ($BRANCH)"
    git -C "$SRC" remote set-url origin "$REPO"
    git -C "$SRC" fetch -q --depth 1 origin "+refs/heads/$BRANCH:refs/remotes/origin/$BRANCH" \
        || fail "could not fetch $BRANCH from $REPO"
    git -C "$SRC" checkout -q -B "$BRANCH" "origin/$BRANCH"
    git -C "$SRC" reset -q --hard "origin/$BRANCH"
else
    say "downloading $REPO ($BRANCH) to $SRC"
    mkdir -p "$(dirname "$SRC")"
    git clone -q --depth 1 -b "$BRANCH" "$REPO" "$SRC" || fail "could not clone $REPO ($BRANCH)"
fi
rev=$(git -C "$SRC" log -1 --format='%h %s' | cut -c1-70)
say "source: $rev"

# ------------------------------------------------------------------ build
jobs=$(nproc 2>/dev/null || echo 2); [ "$jobs" -gt 4 ] && jobs=4
say "building ambed (make -j$jobs; a few minutes on a Pi)"
cd "$SRC/ambed"
make clean >/dev/null
log=$(mktemp)
if ! make -j"$jobs" LDFLAGS="-std=c++11 -pthread -L/usr/local/lib" >"$log" 2>&1; then
    tail -25 "$log"; rm -f "$log"; fail "ambed did not build (last lines above)"
fi
rm -f "$log"
[ -x ./ambed ] || fail "build finished but ./ambed is missing"
ldd ./ambed | grep -q 'libftd2xx.so.*not found' && fail "the new ambed can't find libftd2xx"

# ------------------------------------------------------------------ install
was_active=0
systemctl is-active --quiet ambed 2>/dev/null && was_active=1
[ $was_active = 1 ] && { say "stopping ambed"; systemctl stop ambed; }
mkdir -p /ambed
[ -f /ambed/ambed ] && cp -p /ambed/ambed /ambed/ambed.prev
new_ini=0; [ -f /ambed/ambed.ini ] || new_ini=1
make install >/dev/null
pkgver=$(cat "$HERE/VERSION" 2>/dev/null || echo "?")
cat > /ambed/BUILD <<EOB
repo=$REPO
branch=$BRANCH
commit=$(git -C "$SRC" rev-parse --short HEAD)
built=$(date '+%Y-%m-%d %H:%M')
package=ambed-dashboard $pkgver
EOB
chmod 644 /ambed/BUILD
if [ $new_ini = 1 ]; then
    sed -i "s/^LISTEN_IP=.*/LISTEN_IP=$LISTEN_IP/" /ambed/ambed.ini
    say "new /ambed/ambed.ini with LISTEN_IP=$LISTEN_IP"
else
    say "kept your /ambed/ambed.ini ($(grep -m1 '^LISTEN_IP=' /ambed/ambed.ini 2>/dev/null))"
fi

unit=/etc/systemd/system/ambed.service
if [ -f "$unit" ] && ! cmp -s "$unit" "$SRC/scripts/ambed.service"; then
    cp -p "$unit" "$unit.bak"
    say "ambed.service updated (your old one: $unit.bak)"
fi
install -m 644 "$SRC/scripts/ambed.service" "$unit"
systemctl daemon-reload
systemctl enable ambed >/dev/null 2>&1
systemctl restart ambed

# ------------------------------------------------------------------ check it came up
say "waiting for ambed to start"
since=$(date '+%Y-%m-%d %H:%M:%S')
i=0
while [ $i -lt 30 ]; do
    sleep 1; i=$((i + 1))
    systemctl is-active --quiet ambed || continue
    journalctl -u ambed --since "$since" --no-pager -o cat 2>/dev/null | grep -q 'started and listening' && break
done
journalctl -u ambed --since "$since" --no-pager -o cat 2>/dev/null \
    | grep -E 'Starting AMBEd|channels available|started and listening|Detected|error|Error' | head -8 | sed 's/^/    /'
if systemctl is-active --quiet ambed; then
    say "ambed is running (built from $rev)"
else
    say "ambed is NOT running: see  journalctl -u ambed -n 50"
    [ -f /ambed/ambed.prev ] && say "to go back to the previous build:  sudo cp /ambed/ambed.prev /ambed/ambed && sudo systemctl restart ambed"
    exit 1
fi
