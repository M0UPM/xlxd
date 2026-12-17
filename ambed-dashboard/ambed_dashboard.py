#!/usr/bin/env python3
"""
ambed-dashboard — live web dashboard for ambed.service (AMBEd transcoder for XLXd)

Follows the systemd journal for ambed.service, works out what the daemon is
doing (runs, USB-3003 devices, vocoder channels, streams, rejections, audio
tuning, crashes) and serves it as a web page plus a JSON API.

Python 3.7+ standard library only.

  Live (on the Pi):   ./ambed_dashboard.py --listen 0.0.0.0 --port 8095
  Replay a log file:  ./ambed_dashboard.py --file ambed-log.txt

Endpoints:  /            dashboard
            /api/state   JSON snapshot
"""

import argparse
import base64
import hashlib
import hmac
import json
import os
import re
import socket
import subprocess
import sys
import threading
import time
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

VERSION = "2.4.0"
UNIT = "ambed.service"
MAX_SERVERS = 64          # servers remembered (ambed itself keeps 32)

# codec ids from ambed main.h (brew-tetra): CODEC_NONE 0 ... CODEC_ACELP 5
CODECS = {1: "D-Star", 2: "DMR", 3: "M17", 4: "P25", 5: "TETRA"}
# every mode the dashboard reports on, in display order:
# (name, codec, config key used in X_TO_PCM / PCM_TO_X, how it is vocoded)
MODES = [("D-Star", "AMBE+", "DSTAR", "USB-3003"), ("DMR", "AMBE2+", "DMR", "USB-3003"),
         ("M17", "Codec2", "M17", "software"), ("P25", "IMBE", "P25", "software"),
         ("TETRA", "ACELP", "ACELP", "software (ETSI)")]


def codec_name(n):
    n = int(n)
    if n == 0:
        return None          # empty output slot
    return CODECS.get(n, "Codec %d" % n)

# ------------------------------------------------------------------ regexes
R = {k: re.compile(v) for k, v in {
    # systemd
    "sd_starting": r"^Starting ambed\.service",
    "sd_started": r"^Started ambed\.service",
    "sd_stopping": r"^Stopping ambed\.service",
    "sd_deact": r"Deactivated successfully",
    "sd_exited": r"Main process exited, code=(\w+), status=(\S+)",
    "sd_failed": r"Failed with result '([^']+)'",
    "sd_consumed": r"Consumed (.+?) CPU time(?: over (.+?) wall clock time)?(?:, (.+?) memory peak)?\.?$",
    "sd_restart": r"Scheduled restart job, restart counter is at (\d+)",
    # ambed startup
    "config": r"^Config: (LISTEN_IP=.+)$",
    "cfg_reload": r"^Config: reloading (\S+), changes apply from the next stream",
    "cfg_restart": r"^Config: LISTEN_IP and LISTEN_PORT changes need a restart",
    "cfg_cant": r"^Config: cannot (?:read|open) (\S+?),? (.+)$",
    "cfg_ignored": r"^Config: line (\d+) ignored, (.+)$",
    "version": r"^Starting AMBEd (\S+)",
    "init": r"^Initializing vocodecs",
    "detected": r"^Detected (\d+) USB-FTDI devices",
    "desc": r"^Description : (.+?)\s+Serial : (\S+)",
    "opening": r"^Opening (.+?):(\S+) device",
    "fw": r"^ReadDeviceVersion : (.+)$",
    "ftdi_err": r"^FTDI function (\S+) error (\d+)",
    "channels": r"^Codec interfaces initialized successfully : (\d+) channels",
    "swvoc": r"^Software vocoders : (.+)$",
    "maxstreams": r"^Max concurrent streams: (\d+)",
    "listening": r"^AMBEd started and listening on (\S+)",
    "dscp": r"^Voice packets marked as DSCP (\d+)",
    # streams
    "s_req": r"^Stream Open from (\S+)\s+at (\S+) CodecIn=(\d+)((?:\s+Out\d+=\d+)*)",
    "srv": r"^Server (\S+) at (\S+) (connected|reconnected|lost)",
    "srv_full": r"^Server list full \((\d+) connected\), ignoring (\S+) at (\S+)",
    "outs": r"Out(\d+)=(\d+)",
    "fifo_reset": r"^Res+et+ing (.+?):(\S+) device fifo level due to timeout",
    "unresp": r"^Device (.+?):(\S+) is unresponsive, trying to re-open",
    "sr_try": r"^Trying (\S+) (soft|hard) reset",
    "sr_res": r"^(\S+) (soft|hard) reset (succeeded|failed)",
    "ch_partial": r"^At least one codec interfaces failed to initialize : (\d+) channels",
    "no_id": r"^No free stream id, rejecting",
    "open_err": r"^Error opening stream : (.+)$",
    "io_warn": r"^(Batched read: .+|FTDI_read_packet .+|FTDI_read_bytes\(\d+\) failed.*)$",
    "no_dscp": r"^Voice packets not DSCP marked",
    "c_mode": r"^(\S+) input mode: (.+)$",
    "sock_err": r"^Error opening socket on port (\S+) on ip (\S+)",
    "start_err": r"^Error starting AMBEd",
    "s_reject": r"^Max streams reached \((\d+)\), rejecting",
    "ch_open": r"^Vocodec channel (\S+) -> (\S+) open",
    "s_opened": r"^Opened stream (\d+)",
    "s_timeout": r"^Stream (\d+) activity timeout",
    "ch_closed": r"^Vocodec channel (\S+) -> (\S+) closed",
    "lost": r"^(\d+) of (\d+) packets lost",
    "s_closed": r"^Stream (\d+) closed",
    "fifo_warn": r"PID FIFO (orphan|overflow) drop on channel (\S+)",
    "fifo_sum": r"PID FIFO desync summary: (\d+) orphan drops, (\d+) overflow drops",
    # tuning
    "t_head": r"^Tuning: stream (\d+) (\S+)\s+(\S+) input, (\d+) voice frames of (\d+)",
    "t_lvl": r"^Tuning:\s+(.+?)\s+level\s+(-?[\d.]+) dBFS\s+peak\s+(-?[\d.]+) dBFS\s+clipped ([\d.]+)%",
    "t_agc": (r"^Tuning:\s+AGC\s+target (-?[\d.]+) dBFS\s+speech peaks (-?[\d.]+) dBFS\s+gain average "
              r"([+-]?[\d.]+) dB, ([+-]?[\d.]+) to ([+-]?[\d.]+) dB\s+at limit ([\d.]+)% high ([\d.]+)% low"
              r"\s+limiter ([\d.]+)%"),
    # text-file line format (journalctl default / syslog)
    "line": r"^(\w{3})\s+(\d{1,2}) (\d\d:\d\d:\d\d) (\S+) ([^\[:]+)(?:\[(\d+)\])?: (.*)$",
    "line_iso": r"^(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d+)?[+-]\d{2}:?\d{2}) (\S+) ([^\[:]+)(?:\[(\d+)\])?: (.*)$",
    "boot": r"^-- Boot ([0-9a-f]+) --",
}.items()}

MONTHS = {m: i for i, m in enumerate(
    "Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec".split(), 1)}


def chan_dev(ch):
    """'USB-3003:XS7EF697:1' -> ('XS7EF697', '1')"""
    parts = ch.split(":")
    if len(parts) >= 3:
        return parts[-2], parts[-1]
    return ch, ""


class State:
    """Everything the parser has worked out. Guarded by self.lock."""

    def __init__(self, mode):
        self.lock = threading.Lock()
        self.mode = mode
        self.runs = deque(maxlen=60)
        self.run = None
        self.active = {}
        self.pending = None
        self.chan_map = {}
        self.last_closed = None
        self.tuning_target = None
        self.history = deque(maxlen=400)
        self.rejections = deque(maxlen=2000)
        self.opens = deque(maxlen=5000)   # timestamps of stream opens
        self.events = deque(maxlen=300)
        self.raw = deque(maxlen=600)
        self.boot = None
        self.boots = 0
        self.last_ts = None
        self.lines = 0
        self.restart_counter = 0
        self.crashes = 0
        self.ingest_error = None
        self.servers = {}          # "CALLSIGN at IP" -> info
        self.server_tracking = False   # ambed build logs "Server ... connected/lost"
        self.watchdog_restarts = 0
        self.watchdog_gaveup = False
        self.modes = {}
        self.io_errors = deque(maxlen=500)   # runtime FTDI errors (ts, text)

    # ------------------------------------------------------------ helpers
    def ev(self, ts, level, text):
        self.events.append({"ts": ts, "level": level, "text": text})

    def new_run(self, ts, pid=None, how="systemd"):
        for sv in self.servers.values():
            if sv["state"] == "connected":
                sv["state"] = "waiting"     # ambed restarted: server must send a keepalive again
        prev = self.run
        if prev is not None and getattr(self, "_await_restart", None) is not None:
            prev["no_auto_restart"] = True
        self._await_restart = None
        if self.run and self.run["state"] in ("starting", "initializing", "running", "stopping"):
            self.close_run(ts, "superseded" if how != "boot" else "reboot", "stopped")
        self.active.clear()
        self.chan_map.clear()
        self.pending = None
        self.run = {
            "pid": pid, "start_ts": ts, "state": "starting", "config": {}, "version": None,
            "detected": None, "devices": {}, "dev_order": [], "opening": None,
            "channels": None, "sw_vocoders": None, "max_streams": None, "listen": None,
            "dscp": None, "init_ts": None, "ready_ts": None, "end_ts": None,
            "end_reason": None, "cpu": None, "wall": None, "mem_peak": None,
            "streams": 0, "rejected": 0, "clock_jump": None, "boot": self.boot,
        }
        self.runs.append(self.run)
        return self.run

    def close_run(self, ts, reason, state):
        r = self.run
        if not r:
            return
        if r.get("init_ts") and r.get("ready_ts") is None and r.get("channels") is None and state == "stopped":
            hung = (ts or r["init_ts"]) - r["init_ts"]
            took = "after %s" % fmt_dur(hung) if hung >= 1 else "before the next boot"
            reason = "%s while hung at 'Initializing vocodecs' (%s)" % (reason, took)
            r["hung_init"] = True
            self.ev(ts, "error", "ambed %s never finished initialising — %s %s"
                    % (r["pid"] or "", "rebooted" if reason.startswith("reboot") else "stopped", took))
        r["end_ts"] = ts
        r["end_reason"] = reason
        r["state"] = state
        for s in list(self.active.values()):
            self.finish_stream(s, ts, "daemon ended")
        self.active.clear()
        self.chan_map.clear()

    def finish_stream(self, s, ts, end):
        s["close_ts"] = ts
        s["end"] = end
        s["duration"] = round(ts - s["open_ts"], 1) if ts and s["open_ts"] else None
        self.history.append(s)

    def server(self, cs, ip):
        key = "%s at %s" % (cs, ip)
        sv = self.servers.get(key)
        if sv is None:
            # bounded, like ambed's own list: forget the server that went quiet longest ago
            if len(self.servers) >= MAX_SERVERS:
                quiet = [k for k, v in self.servers.items() if v["state"] != "connected"] or list(self.servers)
                del self.servers[min(quiet, key=lambda k: self.servers[k]["since"] or 0)]
            sv = self.servers[key] = {"name": cs, "ip": ip, "state": "unknown", "since": None,
                                      "first": None, "connects": 0, "losses": 0,
                                      "last_stream": None, "streams": 0}
        return sv

    def find_stream(self, sid):
        if sid in self.active:
            return self.active[sid]
        for s in reversed(self.history):
            if s["id"] == sid:
                return s
        return None

    # ------------------------------------------------------------ ingest
    def feed(self, ts, ident, pid, msg, boot=None):
        with self.lock:
            try:
                self._feed(ts, ident, pid, msg, boot)
            except Exception as e:  # never let one odd line kill the follower
                self.ev(ts, "debug", "parser: %s on %r" % (e, msg[:120]))

    def _feed(self, ts, ident, pid, msg, boot):
        self.lines += 1
        ident = (ident or "").strip()
        if boot and boot != self.boot:
            if self.boot is not None:
                self._after_boot = True
                if getattr(self, "_await_restart", None) is not None and self.run:
                    self.run["no_auto_restart"] = True
                    self._await_restart = None
                self.boots += 1
                self.ev(ts, "warn", "System rebooted")
                if self.run and self.run["state"] in ("starting", "initializing", "running", "stopping"):
                    self.close_run(self.last_ts or ts, "reboot", "stopped")
            self.boot = boot

        # clock jump detection (Pi without RTC: times jump at NTP sync)
        if not msg:
            return
        if getattr(self, "_after_boot", False):
            self._after_boot = False      # first line after a reboot: a time jump is expected
        elif self.last_ts is not None and ts is not None:
            d = ts - self.last_ts
            if d > 6 * 3600 or d < -120:
                days = d / 86400.0
                txt = "System clock jumped %+.1f days (no RTC / NTP sync after boot) — times before this are wrong" % days \
                    if abs(days) >= 1 else "System clock jumped %+.0f min" % (d / 60)
                self.ev(ts, "warn", txt)
                if self.run and self.run["end_ts"] is None:
                    self.run["clock_jump"] = round(d)
        if ts is not None:
            self.last_ts = ts

        level = "info"
        low = msg.lower()
        if "error" in low or "segv" in low or "fail" in low or "core-dump" in low:
            level = "error"
        elif "warning" in low or "rejecting" in low or "timeout" in low:
            level = "warn"
        self.raw.append({"ts": ts, "ident": ident, "pid": pid, "msg": msg, "level": level})

        if ident == "systemd":
            self._systemd(ts, msg)
        elif ident == "ambed":
            self._ambed(ts, pid, msg)
        elif ident == "ambed-watchdog":
            lvl = ("error" if msg.startswith(("Not restarting", "Stick ")) else
                   "good" if "restarted by watchdog" in msg else "warn")
            self.ev(ts, lvl, "Watchdog: " + msg)
            if msg.startswith("Restarting ambed"):
                self.watchdog_restarts += 1
            self.watchdog_gaveup = msg.startswith("Not restarting")
        elif ident == "rmmod":
            pass  # "ftdi_sio not loaded" is the normal ExecStartPre noise
        else:
            if level == "error":
                self.ev(ts, "error", "%s: %s" % (ident, msg))

    def _systemd(self, ts, msg):
        if R["sd_starting"].search(msg):
            self.new_run(ts)
            return
        if R["sd_started"].search(msg):
            if self.run:
                self.run["started_ts"] = ts
            return
        if R["sd_stopping"].search(msg):
            if self.run:
                self.run["state"] = "stopping"
            return
        m = R["sd_exited"].search(msg)
        if m:
            code, status = m.groups()
            r = self.run
            if code == "exited":
                if r and r.get("start_error"):
                    reason = "failed to start: " + r["start_error"]
                elif r and r["state"] in ("starting", "initializing"):
                    reason = "failed to start (exit %s)" % status
                else:
                    reason = "exited with error %s" % status
                self.ev(ts, "error", "ambed " + reason)
                self.close_run(ts, reason, "failed")
            else:
                self.crashes += 1
                reason = "crashed: %s (%s)" % (status, code)
                self.ev(ts, "error", "ambed " + reason)
                self.close_run(ts, reason, "crashed")
            self._await_restart = ts
            return
        m = R["sd_failed"].search(msg)
        if m:
            if self.run and self.run["state"] not in ("crashed", "failed"):
                self.close_run(ts, "failed: " + m.group(1), "crashed")
            return
        if R["sd_deact"].search(msg):
            if self.run and self.run["state"] not in ("crashed", "failed"):
                self.close_run(ts, "stopped", "stopped")
                self.ev(ts, "info", "Service stopped")
            return
        m = R["sd_consumed"].search(msg)
        if m and self.run:
            self.run["cpu"], self.run["wall"], self.run["mem_peak"] = m.groups()
            return
        m = R["sd_restart"].search(msg)
        if m:
            self._await_restart = None
            if self.run and self.runs:
                self.run["auto_restarted"] = True
            self.restart_counter = int(m.group(1))
            self.ev(ts, "warn", "systemd auto-restart #%s" % m.group(1))

    def _ambed(self, ts, pid, msg):
        r = self.run
        if r is None or (pid and r["pid"] and r["pid"] != pid):
            r = self.new_run(ts, pid, how="implicit")
            r["state"] = "running"
        if pid and not r["pid"]:
            r["pid"] = pid

        # ---- streams first (hot path)
        m = R["srv_full"].match(msg)
        if m:
            self.ev(ts, "warn", "ambed's server list is full (%s connected); it ignored %s at %s. "
                    "Lots of unknown servers usually means someone is sending fake keepalives: "
                    "allow UDP 10100+ only from your xlxd server" % m.groups())
            return
        m = R["srv"].match(msg)
        if m:
            cs, ip, what = m.groups()
            self.server_tracking = True
            sv = self.server(cs, ip)
            if what == "lost":
                sv["state"], sv["since"] = "lost", ts
                sv["losses"] += 1
                self.ev(ts, "warn", "xlxd server %s at %s lost — no keepalive for 30 s" % (cs, ip))
            else:
                sv["state"], sv["since"] = "connected", ts
                sv["connects"] += 1
                sv["first"] = sv["first"] or ts
                self.ev(ts, "good", "xlxd server %s at %s %s" % (cs, ip, what))
            return
        m = R["s_req"].match(msg)
        if m:
            src, ip, cin, outs = m.groups()
            sv = self.server(src, ip)
            sv["last_stream"] = ts
            sv["streams"] += 1
            if not self.server_tracking and sv["state"] in ("unknown", "waiting"):
                sv["state"], sv["since"] = "active", ts
            slots = sorted((int(a), int(b)) for a, b in R["outs"].findall(outs or ""))
            self.pending = {
                "id": None, "src": src, "ip": ip, "codec_in": codec_name(cin) or "none",
                "outs": [codec_name(b) for _, b in slots], "mode_note": None,
                "req_ts": ts, "open_ts": ts, "close_ts": None, "device": None, "ch": None,
                "timeout": False, "lost": None, "packets": None, "tuning": None,
                "fifo_orphans": 0, "fifo_overflow": 0, "fifo_warned": False,
                "end": None, "duration": None, "pid": r["pid"],
            }
            return
        m = R["ch_open"].match(msg)
        if m:
            if self.pending:
                dev, ch = chan_dev(m.group(1))
                self.pending["device"], self.pending["ch"] = dev, m.group(1) + " → " + m.group(2)
                self.chan_map[m.group(1)] = self.pending
            return
        m = R["s_opened"].match(msg)
        if m:
            sid = int(m.group(1))
            s = self.pending or {
                "id": None, "src": "?", "ip": "?", "codec_in": "?", "outs": [], "req_ts": ts,
                "open_ts": ts, "close_ts": None, "device": None, "ch": None, "timeout": False,
                "lost": None, "packets": None, "tuning": None, "fifo_orphans": 0,
                "fifo_overflow": 0, "fifo_warned": False, "end": None, "duration": None, "pid": r["pid"]}
            s["id"] = sid
            if sid in self.active:  # id reused without a close line
                self.finish_stream(self.active.pop(sid), ts, "replaced")
            self.active[sid] = s
            self.pending = None
            r["streams"] += 1
            mi = self.modes.setdefault(s["codec_in"], {"in": 0, "out": 0, "last": None})
            mi["in"] += 1
            mi["last"] = ts
            for o in s["outs"]:
                if o:
                    self.modes.setdefault(o, {"in": 0, "out": 0, "last": None})["out"] += 1
            d = r["devices"].get(s["device"]) if s["device"] else None
            if d and d["status"] in ("reopening", "timeout"):
                d["status"] = "ok"
            self.opens.append(ts)
            return
        m = R["s_reject"].match(msg)
        if m:
            p = self.pending or {}
            r["rejected"] += 1
            self.rejections.append({"ts": ts, "src": p.get("src"), "ip": p.get("ip"),
                                    "max": int(m.group(1))})
            self.pending = None
            return
        m = R["s_timeout"].match(msg)
        if m:
            s = self.active.get(int(m.group(1)))
            if s:
                s["timeout"] = True
            return
        m = R["ch_closed"].match(msg)
        if m:
            s = self.chan_map.pop(m.group(1), None)
            if s:
                s["chan_closed_ts"] = ts
            self.last_closed = s
            return
        m = R["lost"].match(msg)
        if m:
            if self.last_closed:
                self.last_closed["lost"], self.last_closed["packets"] = int(m.group(1)), int(m.group(2))
            return
        m = R["s_closed"].match(msg)
        if m:
            sid = int(m.group(1))
            s = self.active.pop(sid, None)
            if s:
                self.finish_stream(s, ts, "timeout" if s["timeout"] else "closed")
            # else: xlxd closing a stream from a previous ambed instance — ignore
            return
        m = R["fifo_warn"].search(msg)
        if m:
            target = None
            for s in self.active.values():
                if target is None or s["open_ts"] >= target["open_ts"]:
                    target = s
            if target:
                target["fifo_warned"] = True
            kind, chan = m.groups()
            what = ("DVStick dropped a packet response (PID FIFO orphan)" if kind == "orphan"
                    else "Input faster than the DVStick can keep up (PID FIFO overflow)")
            self.ev(ts, "warn", "%s on channel %s%s" % (what, chan, " — stream %s" % target["id"] if target else ""))
            return
        m = R["fifo_sum"].search(msg)
        if m:
            s = self.last_closed
            if s:
                s["fifo_orphans"], s["fifo_overflow"] = int(m.group(1)), int(m.group(2))
            return

        # ---- tuning
        if msg.startswith("Tuning:"):
            m = R["t_head"].match(msg)
            if m:
                sid = int(m.group(1))
                s = self.find_stream(sid)
                inp = m.group(3)
                if inp == "NONE" and (s is None or s.get("codec_in") == "TETRA"):
                    inp = "ACELP"     # ambed's GetModeName() has no ACELP case, so TETRA prints as NONE
                t = {"input": inp, "voice": int(m.group(4)), "frames": int(m.group(5)),
                     "ts": ts, "stages": [], "agc": None}
                if s:
                    s["tuning"] = t
                self.tuning_target = t
                return
            t = self.tuning_target
            if not t:
                return
            m = R["t_agc"].match(msg)
            if m:
                g = [float(x) for x in m.groups()]
                t["agc"] = {"target": g[0], "speech_peaks": g[1], "gain_avg": g[2], "gain_min": g[3],
                            "gain_max": g[4], "limit_high": g[5], "limit_low": g[6], "limiter": g[7]}
                return
            m = R["t_lvl"].match(msg)
            if m:
                name = m.group(1).strip()
                name = name.replace("NONE_TO_PCM", "ACELP_TO_PCM").replace("PCM_TO_NONE", "PCM_TO_ACELP")
                t["stages"].append({"name": name, "level": float(m.group(2)),
                                    "peak": float(m.group(3)), "clipped": float(m.group(4))})
            return

        # ---- startup / config
        m = R["cfg_reload"].match(msg)
        if m:
            r["reloading"] = True
            return
        if R["cfg_restart"].match(msg):
            r["restart_needed"] = True
            self.ev(ts, "warn", "ambed.ini changed LISTEN_IP/LISTEN_PORT — restart ambed to apply")
            return
        m = R["cfg_cant"].match(msg)
        if m:
            self.ev(ts, "warn", "Config: cannot read %s — %s" % m.groups())
            return
        m = R["cfg_ignored"].match(msg)
        if m:
            r.setdefault("config_warnings", []).append("line %s: %s" % m.groups())
            self.ev(ts, "warn", "ambed.ini line %s ignored: %s" % m.groups())
            return
        m = R["config"].match(msg)
        if m and r.get("reloading"):
            cfg = dict(kv.split("=", 1) for kv in m.group(1).split() if "=" in kv)
            old = r["config"] or {}
            ch = ["%s %s → %s" % (k, old.get(k, "—"), cfg.get(k, "—"))
                  for k in sorted(set(old) | set(cfg)) if old.get(k) != cfg.get(k)]
            r["config"], r["reloading"], r["reload_ts"] = cfg, False, ts
            if ch:
                r["config_changes"] = ch
            self.ev(ts, "info", "ambed.ini reloaded%s" % (": " + "; ".join(ch) if ch else " (no value changes)"))
            return
        if m:
            cfg = dict(kv.split("=", 1) for kv in m.group(1).split() if "=" in kv)
            prev = None
            for old in reversed(list(self.runs)[:-1]):
                if old["config"]:
                    prev = old["config"]
                    break
            r["config"] = cfg
            if prev:
                ch = ["%s %s → %s" % (k, prev.get(k, "—"), cfg.get(k, "—"))
                      for k in sorted(set(prev) | set(cfg)) if prev.get(k) != cfg.get(k)]
                r["config_changes"] = ch
                if ch:
                    self.ev(ts, "info", "Config changed: " + "; ".join(ch))
            return
        m = R["version"].match(msg)
        if m:
            r["version"] = m.group(1)
            self.ev(ts, "info", "AMBEd %s starting (pid %s)" % (m.group(1), r["pid"]))
            return
        if R["init"].match(msg):
            r["state"], r["init_ts"] = "initializing", ts
            return
        m = R["detected"].match(msg)
        if m:
            r["detected"] = int(m.group(1))
            return
        m = R["desc"].match(msg)
        if m:
            serial = m.group(2)
            r["devices"][serial] = {"serial": serial, "desc": m.group(1).strip(),
                                    "status": "detected", "fw": None, "error": None,
                                    "timeouts": 0, "reopens": 0, "soft_reset": None, "problem_ts": None}
            r["dev_order"].append(serial)
            return
        m = R["opening"].match(msg)
        if m:
            serial = m.group(2)
            d = r["devices"].setdefault(serial, {"serial": serial, "desc": m.group(1),
                                                 "status": "detected", "fw": None, "error": None,
                                                 "timeouts": 0, "reopens": 0, "soft_reset": None,
                                                 "problem_ts": None})
            if serial not in r["dev_order"]:
                r["dev_order"].append(serial)
            d["status"] = "opening"
            r["opening"] = serial
            return
        m = R["fw"].match(msg)
        if m:
            d = r["devices"].get(r["opening"])
            if d:
                if d["status"] == "reopening":
                    self.ev(ts, "good", "%s re-opened" % d["serial"])
                d["status"], d["fw"] = "ok", m.group(1)
            return
        m = R["sr_try"].match(msg)
        if m:
            return
        m = R["sr_res"].match(msg)
        if m:
            kind, how, res = m.groups()
            d = r["devices"].get(r["opening"])
            if d:
                txt = "%s %s reset %s" % (kind, how, res)
                d["soft_reset"] = txt if not d.get("soft_reset") or how == "soft" else d["soft_reset"] + "; " + txt
            if res == "failed":
                self.ev(ts, "error" if how == "hard" else "warn",
                        "%s %s reset failed on %s" % (kind, how, r["opening"]))
            return
        m = R["ch_partial"].match(msg)
        if m:
            r["channels"] = int(m.group(1))
            r["partial_init"] = True
            self.ev(ts, "error", "Some vocoder devices failed to initialise — only %s channels available" % m.group(1))
            return
        m = R["no_id"].match(msg)
        if m:
            p = self.pending or {}
            r["rejected"] += 1
            self.rejections.append({"ts": ts, "src": p.get("src"), "ip": p.get("ip"), "max": None,
                                    "reason": "no free stream id"})
            self.pending = None
            return
        m = R["open_err"].match(msg)
        if m:
            p = self.pending or {}
            r["rejected"] += 1
            self.rejections.append({"ts": ts, "src": p.get("src"), "ip": p.get("ip"), "max": None,
                                    "reason": m.group(1)})
            self.ev(ts, "error", "Stream %s→ not opened: %s" % ((p.get("codec_in") + " ") if p.get("codec_in") else "", m.group(1)))
            self.pending = None
            return
        m = R["io_warn"].match(msg)
        if m:
            self.io_errors.append((ts, m.group(1)))
            if not self.events or self.events[-1]["text"] != "USB read problem: " + m.group(1):
                self.ev(ts, "warn", "USB read problem: " + m.group(1))
            return
        if R["no_dscp"].match(msg):
            r["dscp"] = None
            return
        m = R["sock_err"].match(msg)
        if m and r["state"] == "running":
            self.ev(ts, "error", "Could not open stream socket %s on %s" % m.groups())
            return
        if m:
            port, ip = m.groups()
            r["start_error"] = "could not open %s on %s" % (port, ip)
            r["bind_ip"] = ip
            self.ev(ts, "error", "Could not open %s on %s — that address isn't on this host (yet)" % (port, ip))
            return
        if R["start_err"].match(msg):
            r["state"] = "failed"
            if not r.get("start_error"):
                r["start_error"] = "error starting AMBEd"
            return
        m = R["c_mode"].match(msg)
        if m:
            target = self.pending or (max(self.active.values(), key=lambda x: x["open_ts"]) if self.active else None)
            if target:
                target["mode_note"] = m.group(2)
            return
        m = R["fifo_reset"].match(msg)
        if m:
            d = r["devices"].get(m.group(2))
            if d:
                d["timeouts"] += 1
                d["problem_ts"] = ts
                if d["status"] == "ok":
                    d["status"] = "timeout"
            self.ev(ts, "warn", "%s timed out — FIFO reset" % m.group(2))
            return
        m = R["unresp"].match(msg)
        if m:
            d = r["devices"].get(m.group(2))
            if d:
                d["reopens"] += 1
                d["problem_ts"] = ts
                d["status"] = "reopening"
            r["opening"] = m.group(2)
            self.ev(ts, "error", "%s unresponsive — ambed is re-opening it" % m.group(2))
            return
        m = R["ftdi_err"].match(msg)
        if m and r["state"] == "running" and m.group(1) != "FT_OpenEx":
            # I/O error while running: the device is named by the lines that follow
            self.io_errors.append((ts, "%s error %s" % m.groups()))
            r["io_errors"] = r.get("io_errors", 0) + 1
            txt = "USB I/O error (%s error %s)" % m.groups()
            if not self.events or self.events[-1]["text"] != txt:
                self.ev(ts, "error", txt)
            return
        if m:
            d = r["devices"].get(r["opening"])
            err = "%s error %s" % m.groups()
            if m.group(2) == "2":
                err += " (device not found — usually claimed by the kernel ftdi_sio driver, or still re-enumerating)"
            if d:
                d["status"], d["error"] = "failed", err
            self.ev(ts, "error", "Could not open %s: %s" % (r["opening"], err))
            return
        m = R["channels"].match(msg)
        if m:
            r["channels"] = int(m.group(1))
            if r["channels"] == 0:
                self.ev(ts, "error", "No vocoder channels available — every stream will be rejected")
            return
        m = R["swvoc"].match(msg)
        if m:
            r["sw_vocoders"] = m.group(1)
            return
        m = R["maxstreams"].match(msg)
        if m:
            r["max_streams"] = int(m.group(1))
            return
        m = R["listening"].match(msg)
        if m:
            r["listen"], r["state"], r["ready_ts"] = m.group(1), "running", ts
            order = [r["devices"][x] for x in r["dev_order"] if x in r["devices"]]
            for i, d in enumerate(order):
                if d["status"] == "detected":
                    d["status"] = "not opened"
                    prev = order[i - 1] if i > 0 else None
                    if prev and prev["status"] == "failed":
                        d["error"] = "skipped — ambed pairs it with %s, which failed to open" % prev["serial"]
            self.ev(ts, "good", "Listening on %s — %s channels, max %s streams"
                    % (m.group(1), r["channels"], r["max_streams"]))
            return
        m = R["dscp"].match(msg)
        if m:
            r["dscp"] = int(m.group(1))
            return

    def mode_table(self, r):
        cfg = (r or {}).get("config") or {}
        sw = ((r or {}).get("sw_vocoders") or "").upper()
        out = []
        for name, codec, key, voc in MODES:
            st = self.modes.get(name, {"in": 0, "out": 0, "last": None})
            ig, og = cfg.get(key + "_TO_PCM"), cfg.get("PCM_TO_" + key)
            # TETRA's ACELP vocoder (octetra) is built in and runs in software; ambed's
            # "Software vocoders" line only counts IMBE/Codec2, so go by the config instead
            if name == "TETRA" and ig is None and og is None and not ("ACELP" in sw or "TETRA" in sw):
                voc = "—"
            out.append({"name": name, "codec": codec, "key": key, "vocoder": voc,
                        "in_gain": ig, "out_gain": og, "configured": ig is not None or og is not None,
                        "in": st["in"], "out": st["out"], "last": st["last"]})
        return out

    # ------------------------------------------------------------ snapshot
    def snapshot(self, live):
        with self.lock:
            now = time.time() if self.mode == "journal" else (self.last_ts or time.time())
            r = self.run
            run = dict(r) if r else None
            if run:
                run["devices"] = [r["devices"][s] for s in r["dev_order"] if s in r["devices"]]
                run.pop("dev_order", None)
            busy = {}
            for s in self.active.values():
                if s["device"]:
                    busy[s["device"]] = busy.get(s["device"], 0) + 1
            used = {}
            for s in self.history:
                if r and s["pid"] == r["pid"] and s["device"]:
                    used[s["device"]] = used.get(s["device"], 0) + 1
            for s in self.active.values():
                if s["device"]:
                    used[s["device"]] = used.get(s["device"], 0) + 1
            if run:
                for d in run["devices"]:
                    d["busy"] = busy.get(d["serial"], 0)
                    d["used"] = used.get(d["serial"], 0)

            # timeline: per-minute buckets, last 120 minutes
            span = 120
            start = int(now // 60) * 60 - (span - 1) * 60
            opened = [0] * span
            rejected = [0] * span
            for t in self.opens:
                i = int((t - start) // 60)
                if 0 <= i < span:
                    opened[i] += 1
            for x in self.rejections:
                i = int((x["ts"] - start) // 60)
                if 0 <= i < span:
                    rejected[i] += 1

            hist = list(self.history)[-150:]
            tot_pk = sum(s["packets"] or 0 for s in self.history)
            tot_lost = sum(s["lost"] or 0 for s in self.history)
            fifo = sum(s["fifo_orphans"] for s in self.history)
            rej10 = sum(1 for x in self.rejections if now - x["ts"] <= 600)
            last_tuning = None
            for s in reversed(self.history):
                if s.get("tuning") and s["tuning"]["stages"]:
                    last_tuning = dict(s["tuning"], stream=s["id"], src=s["src"])
                    break

            out = {
                "now": now, "mode": self.mode, "host": socket.gethostname(),
                "dash_version": VERSION, "lines": self.lines, "boots": self.boots,
                "run": run,
                "runs": [_merge({k: v for k, v in x.items() if k not in ("devices", "dev_order")},
                                {"dev_ok": sum(1 for d in x["devices"].values() if d["status"] == "ok"),
                                 "dev_failed": sum(1 for d in x["devices"].values() if d["status"] == "failed")})
                         for x in list(self.runs)[-25:]],
                "active": sorted(self.active.values(), key=lambda s: s["open_ts"]),
                "history": hist[::-1],
                "rejections": list(self.rejections)[-50:][::-1],
                "rejections_total": len(self.rejections), "rejections_10m": rej10,
                "events": list(self.events)[-80:][::-1],
                "raw": list(self.raw)[-300:],
                "timeline": {"start": start, "opened": opened, "rejected": rejected},
                "totals": {"streams": len(self.history) + len(self.active), "packets": tot_pk,
                           "lost": tot_lost, "fifo_orphans": fifo, "crashes": self.crashes,
                           "restart_counter": self.restart_counter},
                "last_tuning": last_tuning,
                "modes": self.mode_table(r),
                "servers": sorted(self.servers.values(), key=lambda v: (v["state"] != "connected", v["name"])),
                "server_tracking": self.server_tracking,
                "watchdog": {"restarts": self.watchdog_restarts, "gave_up": self.watchdog_gaveup},
                "io_errors_10m": sum(1 for t, _ in self.io_errors if now - t <= 600),
                "live": live, "ingest_error": self.ingest_error,
            }
            out["health"] = health(out, now)
            return out


def _merge(a, b):
    a = dict(a)
    a.update(b)
    return a


def health(s, now):
    """Return (level, title, [issues]) — level: ok | warn | bad | down"""
    issues = []
    r = s["run"]
    live = s.get("live") or {}
    lvl = "ok"

    def bump(n):
        order = ["ok", "warn", "bad", "down"]
        return n if order.index(n) > order.index(lvl) else lvl

    if live.get("active_state") and live["active_state"] not in ("active", "reloading", "activating"):
        lvl = bump("down")
        issues.append(("down", "Service is %s (%s)" % (live["active_state"], live.get("sub_state", ""))))
    if r is None:
        return {"level": "down" if live else "warn", "title": "No ambed runs found in the journal",
                "issues": [{"level": l, "text": t} for l, t in issues]}
    if r["state"] == "crashed":
        lvl = bump("down")
        issues.append(("down", "Last run %s" % r["end_reason"]))
    elif r["state"] == "failed":
        lvl = bump("down")
        issues.append(("down", "ambed %s" % (r["end_reason"] or "failed to start")))
        if r.get("bind_ip") and r["bind_ip"] not in ("0.0.0.0", "::"):
            issues.append(("info", "LISTEN_IP=%s wasn't available when ambed started — usually the network "
                                   "isn't up yet at boot. Use LISTEN_IP=0.0.0.0, or add "
                                   "After=network-online.target and Wants=network-online.target to ambed.service"
                           % r["bind_ip"]))
        if r.get("no_auto_restart"):
            issues.append(("warn", "systemd did not restart ambed after it failed — add Restart=on-failure "
                                   "(with RestartSec=15) to ambed.service"))
    elif r.get("hung_init"):
        lvl = bump("bad")
        issues.append(("bad", "Last run never finished initialising: %s" % r["end_reason"]))
    elif r["state"] == "stopped" and not live:
        lvl = bump("warn")
        issues.append(("warn", "Service stopped"))
    if r["state"] == "initializing" and r["init_ts"] and now - r["init_ts"] > 20:
        lvl = bump("bad")
        if r.get("detected") is None:
            where = ("stuck scanning USB for FTDI devices (FT_CreateDeviceInfoList never returned). "
                     "Unplug/replug the sticks or power-cycle the USB ports, then restart ambed")
        elif r.get("opening"):
            where = "stuck opening %s" % r["opening"]
        else:
            where = "stuck setting up the vocoder devices"
        issues.append(("bad", "Hung at 'Initializing vocodecs' for %s — %s" % (fmt_dur(now - r["init_ts"]), where)))
    if r["state"] == "running":
        if r["channels"] == 0:
            lvl = bump("bad")
            issues.append(("bad", "Running with 0 vocoder channels — all streams are being rejected"))
        failed = [d for d in r["devices"] if d["status"] == "failed"]
        notop = [d for d in r["devices"] if d["status"] == "not opened"]
        if failed and all("FT_OpenEx error 2" in (d.get("error") or "") for d in failed):
            issues.append(("info", "FT_OpenEx error 2 = the stick is listed but can't be opened. Most often the kernel's "
                                   "ftdi_sio driver has claimed it again after the sticks re-enumerated: blacklist "
                                   "ftdi_sio in /etc/modprobe.d/ and check lsmod | grep ftdi"))
        if failed:
            lvl = bump("warn")
            issues.append(("warn", "%d device(s) failed to open: %s"
                           % (len(failed), ", ".join(d["serial"] for d in failed))))
        if notop:
            lvl = bump("warn")
            issues.append(("warn", "%d detected device(s) never opened: %s"
                           % (len(notop), ", ".join(d["serial"] for d in notop))))
    if r["state"] == "running":
        for d in r["devices"]:
            if d.get("status") == "reopening":
                lvl = bump("warn")
                issues.append(("warn", "%s stopped responding and is being re-opened" % d["serial"]))
            elif d.get("problem_ts") and now - d["problem_ts"] <= 600:
                lvl = bump("warn")
                issues.append(("warn", "%s had %d timeout(s) / %d re-open(s) in the last 10 min"
                               % (d["serial"], d.get("timeouts", 0), d.get("reopens", 0))))
    if r.get("restart_needed") and r["state"] == "running":
        issues.append(("warn", "ambed.ini has a new LISTEN_IP/LISTEN_PORT — it only applies after a restart"))
    if r.get("config_warnings"):
        issues.append(("warn", "ambed.ini has %d ignored line(s): %s"
                       % (len(r["config_warnings"]), "; ".join(r["config_warnings"][:3]))))
    if r.get("partial_init") and r["state"] == "running":
        lvl = bump("warn")
        issues.append(("warn", "Some vocoder devices failed to initialise — running with %s channels" % r["channels"]))
    if r["state"] == "running" and s.get("server_tracking"):
        lost = [v for v in s.get("servers", []) if v["state"] == "lost"]
        if lost:
            lvl = bump("warn")
            issues.append(("warn", "xlxd server(s) not sending keepalives: " +
                           ", ".join("%s at %s (lost %s ago)" % (v["name"], v["ip"], fmt_dur(now - v["since"])) for v in lost)))
        if not any(v["state"] == "connected" for v in s.get("servers", [])) and r.get("ready_ts") and now - r["ready_ts"] > 60:
            issues.append(("info", "No xlxd server has connected to this ambed since it started — check xlxd's transcoder address and the UDP 10100 port forward"))
    wd = s.get("watchdog") or {}
    if wd.get("gave_up"):
        lvl = bump("bad")
        issues.append(("bad", "The ambed watchdog has stopped restarting ambed (too many restarts in an hour) — check the sticks / USB by hand"))
    if s.get("io_errors_10m"):
        lvl = bump("warn")
        issues.append(("warn", "%d USB I/O error(s) in the last 10 min" % s["io_errors_10m"]))
    if s["rejections_10m"]:
        lvl = bump("warn")
        issues.append(("warn", "%d stream(s) rejected in the last 10 min" % s["rejections_10m"]))
    if r.get("clock_jump"):
        issues.append(("info", "Clock jumped during this run — start time in the journal is not reliable"))
    t = live.get("temp")
    if t is not None:
        if t >= 80:
            lvl = bump("warn")
            issues.append(("warn", "Pi is at %.1f °C — at or past its throttling point" % t))
        elif t >= 70:
            issues.append(("info", "Pi is running warm: %.1f °C" % t))
    cpus = [c for _, c in (live.get("cpus") or [])[-6:]]          # last minute
    if len(cpus) >= 6 and min(cpus) >= 90:
        lvl = bump("warn")
        issues.append(("warn", "CPU has been over 90%% busy for the last minute (%.0f%% now) — "
                               "the software vocoders (P25, M17, TETRA) may not keep up" % cpus[-1]))
    th = live.get("throttled")
    if th and th["flags"]:
        now_bits = [f for f in th["flags"] if f["bit"] < 16]
        past = [f for f in th["flags"] if f["bit"] >= 16]
        if any(f["bit"] == 0 for f in now_bits):
            lvl = bump("bad")
            issues.append(("bad", "Under-voltage right now — USB-3003 sticks may drop off the bus. "
                                  "Check the PSU/cable or move the sticks to a powered hub"))
        elif now_bits:
            lvl = bump("warn")
            issues.append(("warn", "; ".join(f["text"] for f in now_bits)))
        if past and not now_bits:
            uv = any(f["bit"] == 16 for f in past)
            if uv:
                lvl = bump("warn")
            issues.append(("warn" if uv else "info",
                           "Since boot: " + "; ".join(f["text"].replace(" has occurred since boot", "") for f in past)
                           + (" — a likely cause of devices failing to open" if uv else "")
                           + " (%s)" % th["raw"]))
    if live.get("nrestarts"):
        issues.append(("warn", "systemd has auto-restarted ambed %s time(s) since it was last started by hand"
                       % live["nrestarts"]))
    title = {"ok": "Healthy", "warn": "Degraded", "bad": "Not transcoding", "down": "Down"}[lvl]
    if r["state"] == "running" and lvl == "ok":
        title = "Healthy — %d streams max" % (r["max_streams"] or 0)
    return {"level": lvl, "title": title, "issues": [{"level": l, "text": t} for l, t in issues]}


def fmt_dur(sec):
    sec = int(sec)
    if sec < 60:
        return "%ds" % sec
    if sec < 3600:
        return "%dm %ds" % (sec // 60, sec % 60)
    if sec < 86400:
        return "%dh %dm" % (sec // 3600, sec % 3600 // 60)
    return "%dd %dh" % (sec // 86400, sec % 86400 // 3600)


# ------------------------------------------------------------------ live system info
class Live:
    def __init__(self, unit):
        self.unit = unit
        self.cache = None
        self.t = 0
        self.lock = threading.Lock()
        self.temps = deque(maxlen=360)        # (ts, °C) every 10 s = last hour
        self.cpus = deque(maxlen=360)         # (ts, % busy) every 10 s = last hour
        self.model = read_model()
        self.cores = os.cpu_count() or 1
        self._stat = read_cpu_stat()          # for the live % between page refreshes
        self._ambed = None                    # (time, ambed CPU seconds)
        self._cpu_now = None
        self._ambed_now = None

    def start_sampler(self):
        def loop():
            prev = read_cpu_stat()
            while True:
                t = read_temp()
                if t is not None:
                    self.temps.append((round(time.time()), t))
                cur = read_cpu_stat()
                pct = cpu_percent(prev, cur)
                if pct is not None:
                    self.cpus.append((round(time.time()), pct))
                prev = cur
                time.sleep(10)
        threading.Thread(target=loop, daemon=True).start()

    def get(self):
        with self.lock:
            if self.cache is not None and time.time() - self.t < 2:
                return self.cache
            self.cache = self._read()
            self.t = time.time()
            return self.cache

    def _read(self):
        info = {}
        try:
            out = subprocess.run(
                ["systemctl", "show", self.unit, "--no-pager",
                 "-p", "ActiveState", "-p", "SubState", "-p", "MainPID", "-p", "NRestarts",
                 "-p", "ActiveEnterTimestampMonotonic", "-p", "ExecMainStartTimestampMonotonic",
                 "-p", "MemoryCurrent", "-p", "CPUUsageNSec", "-p", "Result"],
                capture_output=True, text=True, timeout=3).stdout
            kv = dict(l.split("=", 1) for l in out.splitlines() if "=" in l)
            info["active_state"] = kv.get("ActiveState")
            info["sub_state"] = kv.get("SubState")
            info["result"] = kv.get("Result")
            info["main_pid"] = kv.get("MainPID")
            info["nrestarts"] = int(kv.get("NRestarts") or 0)
            mono = int(kv.get("ExecMainStartTimestampMonotonic") or kv.get("ActiveEnterTimestampMonotonic") or 0)
            with open("/proc/uptime", encoding="utf-8", errors="replace") as f:
                up = float(f.read().split()[0])
            if mono and info["active_state"] == "active":
                info["uptime"] = max(0, up - mono / 1e6)   # immune to clock jumps
            info["host_uptime"] = up
            mem = kv.get("MemoryCurrent", "")
            info["memory"] = int(mem) if mem.isdigit() else None
            cpu = kv.get("CPUUsageNSec", "")
            info["cpu_s"] = int(cpu) / 1e9 if cpu.isdigit() else None
            # ambed's share of the whole CPU since the last read (needs >= 1.5 s between reads)
            if info["cpu_s"] is not None:
                now = time.monotonic()
                if self._ambed and now - self._ambed[0] >= 1.5 and info["cpu_s"] >= self._ambed[1]:
                    self._ambed_now = round(100.0 * (info["cpu_s"] - self._ambed[1])
                                            / (now - self._ambed[0]) / self.cores, 1)
                if not self._ambed or now - self._ambed[0] >= 1.5:
                    self._ambed = (now, info["cpu_s"])
            info["ambed_cpu"] = self._ambed_now
        except Exception as e:
            info["error"] = str(e)
        info["usb"] = usb_ftdi()
        info["model"] = self.model
        info["temp"] = read_temp()
        info["temps"] = list(self.temps)
        cur = read_cpu_stat()
        pct = cpu_percent(self._stat, cur)
        if pct is not None:
            self._cpu_now = pct
            self._stat = cur
        info["cpu"] = self._cpu_now if self._cpu_now is not None else (self.cpus[-1][1] if self.cpus else None)
        info["cpus"] = list(self.cpus)
        info["cores"] = self.cores
        info["load"] = read_loadavg()
        info["build"] = read_build()
        info["throttled"] = read_throttled()
        return info


THROTTLE_BITS = {
    0: "Under-voltage now", 1: "CPU frequency capped now", 2: "Throttled now",
    3: "Soft temperature limit now", 16: "Under-voltage has occurred since boot",
    17: "CPU frequency capping has occurred since boot", 18: "Throttling has occurred since boot",
    19: "Soft temperature limit has occurred since boot",
}


def read_model():
    try:
        with open("/proc/device-tree/model", encoding="utf-8", errors="replace") as f:
            return f.read().strip("\x00\n ")
    except OSError:
        return None


def read_cpu_stat():
    """(total, idle) jiffies of all CPUs from /proc/stat."""
    try:
        with open("/proc/stat", encoding="utf-8", errors="replace") as f:
            v = [int(x) for x in f.readline().split()[1:]]
        idle = v[3] + (v[4] if len(v) > 4 else 0)          # idle + iowait
        return sum(v[:8]), idle                               # leave out guest time (already in user)
    except (OSError, ValueError, IndexError):
        return None


def cpu_percent(a, b):
    """% of the whole CPU busy between two read_cpu_stat() samples (None if too close)."""
    if not a or not b:
        return None
    dt, di = b[0] - a[0], b[1] - a[1]
    if dt <= 0:
        return None
    return round(max(0.0, min(100.0, 100.0 * (dt - di) / dt)), 1)


def read_build():
    """What install-ambed.sh wrote about the installed ambed: commit, branch, date."""
    try:
        with open("/ambed/BUILD", encoding="utf-8", errors="replace") as f:
            kv = dict(l.strip().split("=", 1) for l in f if "=" in l)
        return {k: kv[k][:80] for k in ("commit", "branch", "built", "repo", "package") if k in kv}
    except OSError:
        return None


def read_loadavg():
    try:
        with open("/proc/loadavg", encoding="utf-8", errors="replace") as f:
            return [float(x) for x in f.read().split()[:3]]
    except (OSError, ValueError):
        return None


def read_temp():
    """SoC temperature in °C from sysfs (no special permissions needed)."""
    try:
        with open("/sys/class/thermal/thermal_zone0/temp", encoding="utf-8", errors="replace") as f:
            return round(int(f.read().strip()) / 1000.0, 1)
    except (OSError, ValueError):
        return None


def read_throttled():
    """Firmware throttle/under-voltage flags. sysfs first, then vcgencmd (needs 'video' group)."""
    raw = None
    for path in ("/sys/devices/platform/soc/soc:firmware/get_throttled",
                 "/sys/devices/platform/axi/axi:firmware/get_throttled"):
        try:
            with open(path, encoding="utf-8", errors="replace") as f:
                raw = int(f.read().strip(), 16)
            break
        except (OSError, ValueError):
            continue
    if raw is None:
        try:
            out = subprocess.run(["vcgencmd", "get_throttled"], capture_output=True,
                                 text=True, timeout=3).stdout
            m = re.search(r"0x([0-9a-fA-F]+)", out)
            if m:
                raw = int(m.group(1), 16)
        except (OSError, subprocess.SubprocessError):
            pass
    if raw is None:
        return None
    return {"raw": "0x%x" % raw, "flags": [{"bit": b, "text": t} for b, t in THROTTLE_BITS.items()
                                            if raw & (1 << b)]}


def usb_ftdi():
    """FTDI devices currently on the USB bus (from sysfs)."""
    found = []
    base = "/sys/bus/usb/devices"
    try:
        for d in os.listdir(base):
            p = os.path.join(base, d)
            try:
                with open(os.path.join(p, "idVendor"), encoding="utf-8", errors="replace") as f:
                    if f.read().strip() != "0403":
                        continue
            except OSError:
                continue

            def rd(n):
                try:
                    with open(os.path.join(p, n), encoding="utf-8", errors="replace") as f:
                        return f.read().strip()
                except OSError:
                    return None
            found.append({"serial": rd("serial"), "product": rd("product"), "port": d})
    except OSError:
        return None
    return found


# ------------------------------------------------------------------ ingesters
def parse_text_line(line, state, year_hint):
    line = line.rstrip("\n")
    if not line.strip():
        return
    m = R["boot"].match(line)
    if m:
        state.feed(state.last_ts, "", None, "", boot=m.group(1))
        return
    m = R["line"].match(line)
    if m:
        mon, day, hms, _host, ident, pid, msg = m.groups()
        try:
            h, mi, se = (int(x) for x in hms.split(":"))
            dt = datetime(year_hint, MONTHS[mon], int(day), h, mi, se)
            if dt.timestamp() > time.time() + 86400:
                dt = dt.replace(year=year_hint - 1)
            ts = dt.timestamp()
        except (KeyError, ValueError):
            ts = state.last_ts
        state.feed(ts, ident, pid, msg, boot=state.boot or "file")
        return
    m = R["line_iso"].match(line)
    if m:
        iso, _host, ident, pid, msg = m.groups()
        iso = re.sub(r"([+-]\d\d)(\d\d)$", r"\1:\2", iso)
        try:
            ts = datetime.fromisoformat(iso).timestamp()
        except ValueError:
            ts = state.last_ts
        state.feed(ts, ident, pid, msg, boot=state.boot or "file")


def ingest_file(path, state):
    year = datetime.now().year
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parse_text_line(line, state, year)


def follow_journal(state, unit, backlog):
    cmd = ["journalctl", "-u", unit, "-o", "json", "--no-pager", "-n", str(backlog), "-f"]
    while True:
        try:
            p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                 text=True, encoding="utf-8", errors="replace", bufsize=1)
            state.ingest_error = None
            for line in p.stdout:
                try:
                    j = json.loads(line)
                except ValueError:
                    continue
                msg = j.get("MESSAGE", "")
                if isinstance(msg, list):  # non-UTF8 messages arrive as byte arrays
                    msg = bytes(msg).decode("utf-8", "replace")
                try:
                    ts = int(j.get("__REALTIME_TIMESTAMP", 0)) / 1e6
                except ValueError:
                    ts = time.time()
                state.feed(ts, j.get("SYSLOG_IDENTIFIER") or j.get("_COMM", ""),
                           j.get("_PID"), msg, boot=j.get("_BOOT_ID"))
            err = p.stderr.read().strip()
            p.wait()
            state.ingest_error = err or "journalctl exited (%s)" % p.returncode
        except FileNotFoundError:
            state.ingest_error = "journalctl not found"
        except Exception as e:
            state.ingest_error = str(e)
        time.sleep(5)


# ------------------------------------------------------------------ web
FONT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts")
FONTS = ("jetbrains-mono-latin-400-normal.woff2", "jetbrains-mono-latin-500-normal.woff2",
         "jetbrains-mono-latin-700-normal.woff2")


def allowed_hosts(extra):
    """Host names the dashboard answers to. IP addresses always work; names must be
    listed, which stops DNS-rebinding pages from reading /api/state through a browser."""
    names = {"localhost", "localhost.localdomain"}
    try:
        hn = socket.gethostname().lower()
        names |= {hn, hn + ".local", socket.getfqdn().lower()}
    except OSError:
        pass
    for h in (extra or "").replace(",", " ").split():
        names.add(h.strip().lower())
    return names


def host_ok(host, names):
    if "*" in names:
        return True
    if not host:
        return False
    h = host.strip().lower()
    if h.startswith("["):                       # [ipv6]:port
        return "]" in h
    if h.count(":") == 1:                       # name:port / ipv4:port
        h = h.split(":", 1)[0]
    elif h.count(":") > 1:                      # bare ipv6
        return True
    if re.fullmatch(r"\d{1,3}(\.\d{1,3}){3}", h):
        return True
    return h in names


def make_handler(state, live, hosts=None, auth=None):
    """auth: None, or (user, sha256-hex of the password) for HTTP basic auth."""
    page = PAGE.encode("utf-8")
    script = re.search(r"<script>(.*?)</script>", PAGE, re.S).group(1)
    sha = base64.b64encode(hashlib.sha256(script.encode("utf-8")).digest()).decode()
    csp = ("default-src 'none'; script-src 'sha256-%s'; style-src 'self' 'unsafe-inline'; "
           "font-src 'self'; img-src 'self' data:; connect-src 'self'; base-uri 'none'; "
           "form-action 'none'; frame-ancestors 'none'" % sha)
    names = hosts if hosts is not None else allowed_hosts("")
    fonts = {}
    for f in FONTS:
        try:
            with open(os.path.join(FONT_DIR, f), "rb") as fh:
                fonts["/fonts/" + f] = fh.read()
        except OSError:
            pass

    class H(BaseHTTPRequestHandler):
        server_version = "ambed-dashboard"
        sys_version = ""
        timeout = 20                 # drop idle / slow clients instead of holding a thread
        protocol_version = "HTTP/1.0"

        def log_message(self, *a):
            pass

        def send(self, code, body, ctype, extra=None, head=False):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store" if not ctype.startswith("font/") else "max-age=86400")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("X-Frame-Options", "DENY")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
            self.send_header("Permissions-Policy", "camera=(), microphone=(), geolocation=()")
            if ctype.startswith("text/html"):
                self.send_header("Content-Security-Policy", csp)
            for k, v in (extra or {}).items():
                self.send_header(k, v)
            self.end_headers()
            if not head:
                self.wfile.write(body)

        def authorised(self):
            if not auth:
                return True
            h = self.headers.get("Authorization", "")
            if not h.startswith("Basic "):
                return False
            try:
                user, _, pw = base64.b64decode(h[6:], validate=True).decode("utf-8").partition(":")
            except (ValueError, UnicodeDecodeError):
                return False
            got = hashlib.sha256(pw.encode("utf-8")).hexdigest()
            return hmac.compare_digest(user.encode("utf-8"), auth[0].encode("utf-8")) & \
                hmac.compare_digest(got.encode(), auth[1].encode())

        def route(self, head=False):
            if not host_ok(self.headers.get("Host"), names):
                return self.send(421, b"unknown host name (add it to AMBED_DASH_HOSTS)\n",
                                 "text/plain; charset=utf-8", head=head)
            if not self.authorised():
                return self.send(401, b"login required\n", "text/plain; charset=utf-8",
                                 {"WWW-Authenticate": 'Basic realm="ambed-dashboard", charset="UTF-8"'}, head)
            path = self.path.split("?", 1)[0]
            if path in ("/", "/index.html"):
                self.send(200, page, "text/html; charset=utf-8", head=head)
            elif path == "/api/state":
                body = json.dumps(state.snapshot(live.get() if live else None)).encode()
                self.send(200, body, "application/json", head=head)
            elif path in fonts:
                self.send(200, fonts[path], "font/woff2", head=head)
            else:
                self.send(404, b"not found\n", "text/plain; charset=utf-8", head=head)

        def do_GET(self):
            self.route()

        def do_HEAD(self):
            self.route(head=True)
    return H


def main():
    ap = argparse.ArgumentParser(description="Live dashboard for ambed.service")
    ap.add_argument("--listen", default=os.environ.get("AMBED_DASH_LISTEN", "0.0.0.0"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("AMBED_DASH_PORT", "8095")))
    ap.add_argument("--unit", default=os.environ.get("AMBED_DASH_UNIT", UNIT))
    ap.add_argument("--backlog", type=int, default=int(os.environ.get("AMBED_DASH_BACKLOG", "20000")),
                    help="journal lines to read at start-up (default 20000)")
    ap.add_argument("--file", help="replay a saved log file instead of following the journal")
    a = ap.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9@_.:-]+", a.unit) or a.unit.startswith("-"):
        sys.exit("bad unit name: %r" % a.unit)

    if a.file:
        state = State("file")
        ingest_file(a.file, state)
        live = None
    else:
        state = State("journal")
        live = Live(a.unit)
        live.start_sampler()
        threading.Thread(target=follow_journal, args=(state, a.unit, a.backlog), daemon=True).start()

    auth = None
    user = os.environ.get("AMBED_DASH_USER", "").strip()
    pwh = os.environ.get("AMBED_DASH_PASSWORD_SHA256", "").strip().lower()
    if user or pwh:
        if not (user and re.fullmatch(r"[0-9a-f]{64}", pwh)):
            sys.exit("AMBED_DASH_USER and AMBED_DASH_PASSWORD_SHA256 (64 hex digits) must both be set")
        auth = (user, pwh)
    # default "*": answer to any host name. List names to restrict it (DNS-rebinding guard).
    hosts = allowed_hosts(os.environ.get("AMBED_DASH_HOSTS", "*").strip() or "*")

    ThreadingHTTPServer.daemon_threads = True
    srv = ThreadingHTTPServer((a.listen, a.port), make_handler(state, live, hosts, auth))
    print("ambed-dashboard %s on http://%s:%d/  (%s)%s" %
          (VERSION, a.listen, a.port, a.file or "journal: " + a.unit,
           "  login required" if auth else ""), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


# ------------------------------------------------------------------ page
PAGE = r"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>AMBEd · ambed.service</title>
<style>
@font-face{font-family:'JetBrains Mono';font-weight:400;font-display:swap;src:url(fonts/jetbrains-mono-latin-400-normal.woff2) format('woff2')}
@font-face{font-family:'JetBrains Mono';font-weight:500;font-display:swap;src:url(fonts/jetbrains-mono-latin-500-normal.woff2) format('woff2')}
@font-face{font-family:'JetBrains Mono';font-weight:700;font-display:swap;src:url(fonts/jetbrains-mono-latin-700-normal.woff2) format('woff2')}
/* ambed-dashboard — text-console style: green phosphor on black, monospace, line-drawn panels */
:root{color-scheme:dark;
--g:#39ff6a;--gd:#1d9a43;--gb:#b6ffca;--am:#ffb000;--or:#ff8a3d;--rd:#ff5f56;--cy:#5ff2ff;--mg:#d77cff;
--text:#9dffb6;--muted:#3fae5f;--line:rgba(57,255,106,.18);
/* roles used by the charts / JS */
--surface-1:#000;--surface-2:#020a04;--text-primary:var(--gb);--text-secondary:var(--muted);
--series-1:var(--g);--good:var(--g);--warning:var(--am);--serious:var(--or);--critical:var(--rd);
--mono:"JetBrains Mono",ui-monospace,SFMono-Regular,"DejaVu Sans Mono",Consolas,monospace}
*{box-sizing:border-box}
html,body{background:#000}
body{margin:0;color:var(--text);font:400 14px/1.5 var(--mono);text-shadow:0 0 4px rgba(57,255,106,.35)}
body::before{content:"";position:fixed;inset:0;pointer-events:none;z-index:50;
  background:repeating-linear-gradient(to bottom,rgba(0,0,0,0) 0,rgba(0,0,0,0) 2px,rgba(0,0,0,.22) 3px),
             radial-gradient(ellipse at center,transparent 60%,rgba(0,0,0,.55) 100%)}
a{color:inherit}
b{color:var(--gb);font-weight:700}
.muted{color:var(--muted)}
.mono{font:inherit}
/* ---- frame: side menu + content */
.frame{display:grid;grid-template-columns:200px minmax(0,1fr);gap:0 18px;max-width:1520px;margin:0 auto;padding:16px 16px 36px;overflow-x:clip}
.content{min-width:0}
.side{position:sticky;top:16px;align-self:start;display:flex;flex-direction:column;border:1px solid var(--g);padding:12px 0 10px;counter-reset:fk}
.side .head{color:var(--gb);font-weight:700;letter-spacing:.1em;padding:0 14px 10px;border-bottom:1px dashed var(--gd);margin-bottom:6px}
.side .head::before{content:"## ";color:var(--gd)}
.side nav{display:flex;flex-direction:column}
.side nav a{display:block;padding:3px 14px;text-decoration:none;text-transform:uppercase;letter-spacing:.04em;counter-increment:fk}
.side nav a::before{content:counter(fk,decimal-leading-zero) " ";color:var(--gd);width:2.4em;display:inline-block}
.side nav a:hover{background:var(--g);color:#000;text-shadow:none}
.side nav a:hover::before{color:#000}
.mnav{display:none}
/* ---- header */
.hrow{display:flex;justify-content:space-between;align-items:flex-end;gap:18px;flex-wrap:wrap;padding:0 0 4px}
.title{font-size:26px;font-weight:700;line-height:1.2;letter-spacing:.06em;color:var(--gb);text-transform:uppercase}
.title::before{content:"> ";color:var(--gd)}
.title::after{content:"█";color:var(--g);margin-left:6px;animation:blink 1.1s steps(1) infinite}
@keyframes blink{50%{opacity:0}}
.ver,.by{font-size:13px;color:var(--muted);margin-top:4px}
.ver b{color:var(--g)}
.clock{text-align:right}
.clock .t{font-size:30px;font-weight:700;color:var(--gb);font-variant-numeric:tabular-nums}
.clock .d{font-size:12.5px;letter-spacing:.08em;color:var(--muted);text-transform:uppercase}
.badge{display:inline-flex;align-items:center;gap:8px;margin-top:12px;padding:2px 10px;border:1px solid var(--g);color:var(--g);font-weight:700;letter-spacing:.06em;text-transform:uppercase}
.badge::before{content:"STATUS:";color:var(--muted);font-weight:400}
.badge .dot{display:none}
.badge.warn{border-color:var(--am);color:var(--am)}
.badge.bad{border-color:var(--or);color:var(--or)}
.badge.down{border-color:var(--rd);color:var(--rd);animation:blink 1s steps(1) infinite}
.badge #upd{color:var(--muted);font-weight:400;text-transform:none}
.rule{margin:14px 0 22px;overflow:hidden;white-space:nowrap;color:var(--gd);font-size:13px;max-width:100%}
.rule::before{content:"════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════"}
/* ---- layout */
main{display:grid;gap:26px 18px;grid-template-columns:repeat(12,minmax(0,1fr))}
.c12{grid-column:span 12}.c7{grid-column:span 7}.c6{grid-column:span 6}.c5{grid-column:span 5}
@media(max-width:1100px){.c7,.c6,.c5{grid-column:span 12}}
/* ---- panels: line box with the title in the top border */
.card{position:relative;min-width:0;border:1px solid var(--g);padding:18px 16px 12px;scroll-margin-top:20px}
.card h2{position:absolute;top:-.85em;left:12px;margin:0;padding:0 6px;background:#000;display:flex;align-items:center;gap:6px;
  font-size:14px;font-weight:700;line-height:1.5;letter-spacing:.06em;color:var(--gb);text-transform:uppercase}
.card h2::before{content:"["}
.card h2::after{content:"]";order:4}
.card h2::before,.card h2::after{color:var(--g)}
.card h2 .n{order:3;font-weight:400;font-size:13px;color:var(--am);text-transform:none}
.card h2 input.f{order:5;margin-left:10px}
.card .desc{font-size:12.5px;color:var(--muted);margin:0 0 10px}
.card .desc::before{content:"# "}
/* ---- status lines: [ OK ] [WARN] ... */
.issues{display:flex;flex-direction:column;gap:2px}
.issue{--x:var(--g);display:flex;gap:12px;align-items:baseline;color:var(--x)}
.issue .ic{font-size:0;flex:none}
.issue .ic::before{font-size:14px;font-weight:700}
.issue.ok .ic::before{content:"[ OK ]"}.issue.info .ic::before{content:"[INFO]"}.issue.warn .ic::before{content:"[WARN]"}
.issue.bad .ic::before{content:"[FAIL]"}.issue.down .ic::before{content:"[DOWN]"}
.issue.info{--x:var(--cy)}.issue.warn{--x:var(--am)}.issue.bad{--x:var(--or)}.issue.down{--x:var(--rd)}
/* ---- KPI tiles */
.kpis{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:12px}
@media(max-width:620px){.kpis{grid-template-columns:repeat(2,minmax(0,1fr))}.kpis .kpi:last-child:nth-child(odd){grid-column:span 2}}
.kpi{min-width:0;border:1px dashed var(--gd);padding:8px 12px}
.kpi .l{color:var(--muted);font-size:12.5px;letter-spacing:.04em;text-transform:uppercase}
.kpi .l::after{content:":"}
.kpi .v{font-size:26px;font-weight:700;line-height:1.25;color:var(--gb);font-variant-numeric:tabular-nums;margin-top:2px}
.kpi .s{font-size:12px;color:var(--muted)}
/* ---- tables */
table{width:100%;border-collapse:collapse;font-size:13px;font-variant-numeric:tabular-nums}
th{text-align:left;font-weight:700;font-size:12.5px;text-transform:uppercase;color:var(--gb);border-bottom:1px dashed var(--g);padding:3px 14px 3px 0;white-space:nowrap}
td{padding:3px 14px 3px 0;vertical-align:top}
table tr:hover td{background:var(--g);color:#000;text-shadow:none}
table tr:hover td *{color:#000!important}
.scroll{max-height:440px;overflow:auto}
.scroll th{position:sticky;top:0;background:#000;z-index:1}
#devices{overflow-x:auto}#devices td:last-child{word-break:break-all;min-width:160px}
/* ---- tags: [TEXT] */
.pill{--x:var(--muted);color:var(--x);font-weight:700;font-size:12.5px;white-space:nowrap;text-transform:uppercase}
.pill::before{content:"["}.pill::after{content:"]"}
.pill i{display:none}
.pill.good{--x:var(--g)}.pill.blue{--x:var(--cy)}.pill.warning{--x:var(--am)}.pill.serious{--x:var(--or)}.pill.critical{--x:var(--rd)}
/* ---- active streams */
.streams{display:grid;grid-template-columns:repeat(auto-fill,minmax(260px,1fr));gap:12px}
.stream{border:1px solid var(--cy);padding:6px 10px}
.stream .top{display:flex;justify-content:space-between;align-items:baseline;color:var(--cy);font-weight:700;text-transform:uppercase}
.stream .dur{font-size:20px;font-weight:700;color:var(--cy);font-variant-numeric:tabular-nums}
.empty{color:var(--muted);padding:12px 0;text-align:center;letter-spacing:.04em;text-transform:uppercase}
.empty::before{content:"-- "}.empty::after{content:" --"}
/* ---- config, journal, events */
.cfg{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:2px 20px;font-size:13px}
.cfg div{display:flex;justify-content:space-between;gap:8px;border-bottom:1px dotted var(--line);padding:3px 0}
.cfg b{font-weight:400;color:var(--muted)}.cfg span{color:var(--gb)}
.cfg .chg span{color:var(--am)}
.log{font-size:12.5px;line-height:1.55;max-height:440px;overflow:auto;white-space:pre-wrap;word-break:break-word}
.log .error{color:var(--rd)}.log .warn{color:var(--am)}.log .t{color:var(--muted)}.log .sd{color:var(--cy)}
input.f{background:#000;border:1px solid var(--g);color:var(--gb);font:400 13px var(--mono);padding:0 8px;width:200px}
input.f:focus{outline:none;background:#031a09}
.ev{display:flex;gap:10px;padding:1px 0;font-size:13px}
.ev .t{color:var(--muted);white-space:nowrap;font-variant-numeric:tabular-nums}
/* ---- charts, tooltip, hints, footer */
.legend{display:flex;gap:18px;flex-wrap:wrap;font-size:12.5px;color:var(--muted);margin-bottom:8px}
.legend span{display:inline-flex;align-items:center;gap:6px}.legend i{width:12px;height:8px;display:inline-block}
svg text{fill:var(--muted);font-family:var(--mono);font-size:11px}
.tip{position:fixed;pointer-events:none;display:none;z-index:60;white-space:nowrap;background:#000;border:1px solid var(--g);padding:4px 10px;color:var(--gb);font-size:12.5px}
.hint{display:flex;gap:10px;align-items:baseline;margin-top:10px;font-size:13px;color:var(--am)}
.hint::before{content:"!";font-weight:700}
.hint.okh{color:var(--g)}.hint.okh::before{content:"✓"}
.hint b{color:inherit}
.foot{grid-column:span 12;display:flex;align-items:center;gap:10px;color:var(--muted);font-size:12.5px}
.foot::before,.foot::after{content:"";flex:1;border-top:1px dashed var(--gd)}
/* tuning history on a phone: one block per stream, label: value */
@media(max-width:620px){
  #tunhist table,#tunhist tbody,#tunhist tr,#tunhist td{display:block}
  #tunhist tr:first-child{display:none}
  #tunhist tr{display:grid;grid-template-columns:1fr 1fr;gap:0 16px;border-bottom:1px dashed var(--gd);padding:4px 0}
  #tunhist td{display:flex;justify-content:space-between;gap:10px;padding:0}
  #tunhist td::before{content:attr(data-l);color:var(--muted);white-space:nowrap}
  #tunhist td>*{white-space:nowrap}}
/* ---- phone */
@media(max-width:860px){
  .frame{grid-template-columns:1fr;padding:12px 10px 30px}.side{display:none}.title{font-size:20px}.clock .t{font-size:24px}
  .mnav{display:flex;flex-wrap:wrap;gap:6px;margin:10px 0 0}.mnav a{border:1px solid var(--g);padding:0 8px;text-decoration:none;text-transform:uppercase;font-size:13px}}
</style></head><body>
<div class="frame">
  <aside class="side">
    <div class="head">AMBED</div>
    <nav>
      <a href="#overview">Status</a><a href="#servers-card">Servers</a><a href="#streams">Streams</a><a href="#modes-card">Modes</a><a href="#devices-card">Devices</a><a href="#events-card">Events</a>
      <a href="#activity">Activity</a><a href="#audio">Audio</a><a href="#history-card">History</a><a href="#runs-card">Runs</a><a href="#config-card">Config</a><a href="#journal">Journal</a>
    </nav>
  </aside>
  <div class="content">
    <header class="hdr">
      <div class="hrow">
        <div>
          <div class="title">AMBEd Transcoder</div>
          <div class="ver"><b>AMBEd</b> Version <span id="ver">—</span><span class="muted" id="build"></span></div>
          <div class="by" id="sub">ambed.service</div>
        </div>
        <div class="clock"><div class="t" id="clock">--:--:--</div><div class="d" id="cdate"></div></div>
      </div>
      <div class="badge" id="badge"><span class="dot"></span><span id="htitle">Loading…</span><span id="upd"></span></div>
      <nav class="mnav">
        <a href="#overview">Status</a><a href="#servers-card">Servers</a><a href="#streams">Streams</a><a href="#modes-card">Modes</a><a href="#devices-card">Devices</a><a href="#events-card">Events</a>
        <a href="#activity">Activity</a><a href="#audio">Audio</a><a href="#history-card">History</a><a href="#runs-card">Runs</a><a href="#config-card">Config</a><a href="#journal">Journal</a>
      </nav>
      <div class="rule"></div>
    </header>
<main>
  <section class="card c12" id="overview"><h2>Status</h2><p class="desc">Health of ambed.service and anything that needs attention.</p><div class="issues" id="issues"></div></section>
  <section class="c12 kpis" id="kpis"></section>

  <section class="card c12" id="servers-card"><h2>Connected Servers <span class="n" id="srvN"></span></h2><p class="desc" id="srvDesc">xlxd servers using this transcoder.</p><div id="servers"></div></section>

  <section class="card c12" id="streams"><h2>Active Streams <span class="n" id="actN"></span></h2><p class="desc">Streams being transcoded right now.</p><div id="active"></div></section>

  <section class="card c12" id="modes-card"><h2>Modes</h2><p class="desc">Every codec AMBEd transcodes, its gain settings and how often it has been used.</p><div id="modes"></div></section>

  <section class="card c12" id="devices-card"><h2>Vocoder Devices <span class="n" id="devN"></span></h2><p class="desc">USB-3003 / DVstick vocoders found at start-up, how they are being used and any problems since.</p><div id="devices"></div></section>
  <section class="card c12" id="events-card"><h2>Events</h2><p class="desc">Starts, stops, crashes and warnings.</p><div class="scroll" style="max-height:320px" id="events"></div></section>

  <section class="card c12" id="activity"><h2>Stream Activity</h2><p class="desc">Streams opened and rejected per minute over the last 2 hours.</p>
    <div class="legend"><span><i style="background:var(--series-1)"></i>Streams opened / min</span><span><i style="background:var(--critical)"></i>Rejected / min</span></div>
    <div id="timeline"></div></section>

  <section class="card c12" id="audio"><h2>Audio Levels</h2><p class="desc" id="tunN">Last tuned stream.</p><div id="levels"></div></section>
  <section class="card c12"><h2>Audio Tuning History <span class="n" id="tunhN"></span></h2><p class="desc">Levels logged at the end of each stream (TUNING_LOG=1), newest first.</p><div id="tunhist"></div></section>

  <section class="card c12" id="history-card"><h2>Stream History <span class="n" id="histN"></span></h2><p class="desc">Completed streams, newest first.</p><div class="scroll" id="history"></div></section>

  <section class="card c12" id="runs-card"><h2>Service Runs</h2><p class="desc">Each start of ambed.service and how it ended.</p><div class="scroll" style="max-height:360px" id="runs"></div></section>

  <section class="card c12" id="config-card"><h2>Configuration</h2><p class="desc">Settings logged by the current run.</p><div id="config"></div></section>

  <section class="card c12" id="journal"><h2>Journal <input class="f" id="filter" placeholder="Filter…"></h2><p class="desc">Latest lines from journalctl -u ambed.service.</p><div class="log" id="log"></div></section>
  <div class="foot" id="foot"></div>
</main>
  </div>
</div>
<div class="tip" id="tip"></div>
<script>
const $=id=>document.getElementById(id);
const esc=s=>String(s??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
let S=null, fetchedAt=0;

function now(){return S? (S.mode==='journal'? Date.now()/1000 : S.now) : Date.now()/1000}
function dur(s){if(s==null||isNaN(s))return'—';s=Math.max(0,Math.round(s));
  if(s<60)return s+'s';if(s<3600)return Math.floor(s/60)+'m '+(s%60)+'s';
  if(s<86400)return Math.floor(s/3600)+'h '+Math.floor(s%3600/60)+'m';return Math.floor(s/86400)+'d '+Math.floor(s%86400/3600)+'h'}
function tfmt(ts,full){if(!ts)return'—';const d=new Date(ts*1000);
  const t=d.toLocaleTimeString([], {hour:'2-digit',minute:'2-digit',second:'2-digit',hour12:false});
  const today=new Date(now()*1000).toDateString()===d.toDateString();
  return (full||!today)? d.toLocaleDateString([], {day:'2-digit',month:'short'})+' '+t : t}
function ago(ts){return ts? dur(now()-ts)+' ago':'—'}
function pill(cls,txt){return `<span class="pill ${cls}"><i></i>${esc(txt)}</span>`}
function bytes(n){if(n==null)return'—';const u=['B','KB','MB','GB'];let i=0;while(n>=1024&&i<3){n/=1024;i++}return n.toFixed(i?1:0)+' '+u[i]}
const LV={ok:'ok',warn:'warn',bad:'bad',down:'down'};
const ICON={down:'✖',bad:'!',warn:'▲',info:'i',ok:'✓'};

async function load(){
  try{const r=await fetch('api/state',{cache:'no-store'});S=await r.json();fetchedAt=Date.now();render()}
  catch(e){$('htitle').textContent='Dashboard offline';$('badge').className='badge down'}
}
function render(){
  const r=S.run, h=S.health, L=S.live||{};
  $('badge').className='badge '+LV[h.level];$('htitle').textContent=h.title;
  $('sub').textContent=`ambed.service on ${S.host}${L.model?' · '+L.model:''}${S.mode==='file'?' · replaying log file':''}`;
  $('ver').textContent=(r&&r.version)||'—';
  const B=L.build; $('build').textContent=B&&B.commit? ` · build ${B.commit}${B.branch?' ('+B.branch+')':''}${B.built?' '+B.built:''}` : '';
  $('upd').textContent=' · '+(S.mode==='file'?'log ends '+tfmt(S.now,true):new Date().toLocaleTimeString([], {hour12:false}));

  // issues
  let iss=h.issues.slice();
  if(S.ingest_error) iss.unshift({level:'bad',text:'Journal reader: '+S.ingest_error});
  if(!iss.length) iss=[{level:'ok',text: r&&r.state==='running'?`Transcoding normally — listening on ${r.listen}, ${r.channels} vocoder channels`:'No problems found'}];
  $('issues').innerHTML=iss.map(i=>`<div class="issue ${i.level}"><span class="ic">${ICON[i.level]||'•'}</span><span>${esc(i.text)}</span></div>`).join('');

  // kpis
  const up = L.uptime!=null? L.uptime : (r&&r.state==='running'&&r.start_ts? now()-(r.ready_ts||r.start_ts):null);
  const lostPct=S.totals.packets? (100*S.totals.lost/S.totals.packets):0;
  const k=[
    ['State', r? r.state : '—', L.active_state? `systemd: ${L.active_state}/${L.sub_state}` : (r&&r.end_reason? r.end_reason:'')],
    ['Uptime', r&&r.state==='running'? dur(up):'—', r? `pid ${r.pid||'—'}${L.memory!=null?' · '+bytes(L.memory)+' RAM':(r.mem_peak?' · '+r.mem_peak+' peak':'')}${r.clock_jump&&L.uptime==null?' · clock jumped':''}`:''],
    ['Active streams', `${S.active.length}<span class="muted" style="font-size:16px"> / ${r&&r.max_streams!=null?r.max_streams:'—'}</span>`, r? `${r.channels??'—'} vocoder channels`:''],
    ['Streams this run', r? r.streams:'—', `${S.totals.streams} in journal`],
    ['Rejected', S.rejections_total, `${S.rejections_10m} in last 10 min`],
    ['Packet loss', lostPct.toFixed(2)+'%', `${S.totals.lost} of ${S.totals.packets.toLocaleString()} · ${S.totals.fifo_orphans} FIFO drops`],
    ['Crashes', S.totals.crashes, L.nrestarts!=null? `${L.nrestarts} auto-restarts now`: `restart counter ${S.totals.restart_counter}`],
    ['Pi temperature', L.temp!=null? `${tempDot(L.temp)}${L.temp.toFixed(1)}<span class="muted" style="font-size:16px"> °C</span>`:'—',
      L.temp!=null? tempSub(L) : (S.mode==='file'?'live only':'not available'), 'temp'],
    ['CPU load', L.cpu!=null? `${cpuDot(L.cpu)}${L.cpu.toFixed(0)}<span class="muted" style="font-size:16px"> %</span>`:'—',
      L.cpu!=null? cpuSub(L) : (S.mode==='file'?'live only':'not available'), 'cpu'],
  ];
  $('kpis').innerHTML=k.map(([l,v,s,id])=>`<div class="kpi"${id?` id="kpi-${id}"`:''}><div class="l">${l}</div><div class="v">${v}</div><div class="s">${esc(s)}</div>${id==='temp'?'<div id="tspark"></div>':id==='cpu'?'<div id="cspark"></div>':''}</div>`).join('');
  drawTempSpark(L); drawCpuSpark(L);

  // active streams
  $('actN').textContent=S.active.length? `${S.active.length} now`:'';
  $('active').innerHTML=S.active.length? '<div class="streams">'+S.active.map(s=>`<div class="stream">
    <div class="top"><span>Stream ${s.id} · ${esc(s.src)}</span><span class="dur" data-open="${s.open_ts}">${dur(now()-s.open_ts)}</span></div>
    <div class="muted mono">${esc(s.ip)}</div>
    <div style="margin:6px 0">${pill('blue',s.codec_in+' in')} → ${outsHtml(s.outs)}</div>
    ${s.mode_note?`<div class="muted" style="font-size:12px;margin-bottom:4px">${esc(s.mode_note)}</div>`:''}
    <div class="muted" style="font-size:12px">${esc(s.device||'no channel')} ${s.timeout?pill('warning','activity timeout'):''} ${s.fifo_warned?pill('serious','FIFO drop'):''}</div></div>`).join('')+'</div>'
    : '<div class="empty">No streams open — idle</div>';

  // devices
  const usb=L.usb; const usbSet=new Set((usb||[]).map(u=>u.serial));
  if(r&&r.devices.length){
    $('devN').textContent=`${r.devices.filter(d=>d.status==='ok').length} of ${r.detected??r.devices.length} opened`;
    $('devices').innerHTML=`<table><tr><th>Serial</th><th>Status</th><th>Busy</th><th>Streams (run)</th><th>Problems</th>${usb?'<th>On USB now</th>':''}<th>Firmware / error</th></tr>`+
      r.devices.map(d=>{const st={ok:pill('good','open'),failed:pill('critical','failed'),'not opened':pill('warning','not opened'),opening:pill('warning','opening…'),detected:pill('','detected'),reopening:pill('critical','re-opening'),timeout:pill('warning','timed out')}[d.status]||esc(d.status);
        const prob=[d.timeouts?pill('warning',d.timeouts+' timeout'+(d.timeouts>1?'s':'')):'',d.reopens?pill('critical',d.reopens+' re-open'+(d.reopens>1?'s':'')):''].filter(Boolean).join(' ')||'<span class="muted">none</span>';
        return `<tr><td class="mono">${esc(d.serial)}<div class="muted" style="font-size:11.5px">${esc(d.desc)}</div></td><td>${st}${d.soft_reset?`<div class="muted" style="font-size:11px;margin-top:3px">${esc(d.soft_reset)}</div>`:''}</td>
        <td>${d.busy?pill('blue',d.busy+' stream'+(d.busy>1?'s':'')):'<span class="muted">idle</span>'}</td><td>${d.used}</td><td>${prob}</td>
        ${usb?`<td>${usbSet.has(d.serial)?pill('good','present'):pill('critical','missing')}</td>`:''}
        <td class="mono muted" style="font-size:11.5px">${esc(d.error||d.fw||'')}</td></tr>`}).join('')+'</table>'+
      (usb? (()=>{const extra=usb.filter(u=>!r.devices.find(d=>d.serial===u.serial));return extra.length?`<div class="hint">FTDI device(s) on USB not used by this run: ${extra.map(u=>esc(u.serial+' ('+(u.product||'?')+')')).join(', ')}</div>`:''})():'')+
      (r.sw_vocoders?`<div class="muted" style="margin-top:8px;font-size:12.5px">Software vocoders: ${esc(r.sw_vocoders)}</div>`:'');
  } else {
    $('devN').textContent='';
    $('devices').innerHTML=`<div class="empty">${r&&r.state==='initializing'?'Waiting for device detection…':'No devices reported in this run'}</div>`;
  }

  // events
  $('events').innerHTML=S.events.length? S.events.map(e=>`<div class="ev"><span class="t">${tfmt(e.ts)}</span><span>${e.level==='error'?pill('critical','error'):e.level==='warn'?pill('warning','warn'):e.level==='good'?pill('good','ok'):''} ${esc(e.text)}</span></div>`).join('') : '<div class="empty">No events</div>';

  serversTable();
  modesTable();
  drawTimeline(); drawLevels(); tuningTable();

  // history
  $('histN').textContent=S.history.length? `last ${S.history.length}`:'';
  $('history').innerHTML=S.history.length? `<table><tr><th>#</th><th>Opened</th><th>Duration</th><th>From</th><th>Codec</th><th>Device</th><th>Voice / frames</th><th>Lost</th><th>Ended</th></tr>`+
    S.history.map(s=>{const t=s.tuning;const lost=s.packets? s.lost+' / '+s.packets:'—';
      const end=s.end==='timeout'?pill('warning','timeout'):s.end==='closed'?pill('good','closed'):pill('serious',s.end);
      return `<tr><td>${s.id}</td><td>${tfmt(s.open_ts)}</td><td>${dur(s.duration)}</td><td>${esc(s.src)} <span class="muted mono">${esc(s.ip)}</span></td>
      <td>${esc(s.codec_in)} → ${outsHtml(s.outs)}</td><td class="mono">${esc(s.device||'—')}</td>
      <td>${t? t.voice+' / '+t.frames : '<span class="muted">—</span>'}</td><td>${s.lost?`<b style="color:var(--critical)">${lost}</b>`:lost}${s.fifo_orphans?' '+pill('serious',s.fifo_orphans+' FIFO'):''}</td><td>${end}</td></tr>`}).join('')+'</table>'
    : '<div class="empty">No completed streams yet</div>';

  // runs
  $('runs').innerHTML=`<table><tr><th>Started</th><th>PID</th><th>Listen</th><th>Devices</th><th>Channels</th><th>Max</th><th>Streams</th><th>Rejected</th><th>Outcome</th><th>Ran for</th><th>CPU</th></tr>`+
    S.runs.slice().reverse().map(x=>{
      let oc; if(x.state==='running') oc=pill('good','running'); else if(x.state==='crashed'||x.state==='failed') oc=pill('critical',x.end_reason);
      else if(x.hung_init) oc=pill('serious', /reboot/.test(x.end_reason||'')?'rebooted — hung at init':'stopped — hung at init');
      else if(x.state==='initializing') oc=pill('serious', x.end_ts?'hung at init':'initializing'); else if(x.state==='stopped'){
        oc = x.channels==null && x.init_ts ? pill('serious','stopped — hung at init') : pill('',x.end_reason||'stopped')} else oc=pill('warning',x.state);
      const devs = x.detected==null? '—' : `${x.dev_ok}/${x.detected}${x.dev_failed?' <span style="color:var(--critical)">('+x.dev_failed+' failed)</span>':''}`;
      const ran = x.wall || (x.end_ts&&x.start_ts? dur(x.end_ts-x.start_ts) : (x.state==='running'? dur((L.uptime!=null&&x===S.runs[S.runs.length-1])?L.uptime:now()-x.start_ts):'—'));
      return `<tr><td>${tfmt(x.start_ts,true)}${x.clock_jump?' '+pill('warning','clock jump'):''}</td><td class="mono">${esc(x.pid||'—')}</td><td class="mono">${esc(x.listen|| (x.config&&x.config.LISTEN_IP? x.config.LISTEN_IP+':'+x.config.LISTEN_PORT+' *' :'—'))}</td>
      <td>${devs}</td><td>${x.channels??'—'}</td><td>${x.max_streams??'—'}</td><td>${x.streams}</td><td>${x.rejected||''}</td><td>${oc}</td><td>${esc(ran)}</td><td class="muted">${esc(x.cpu||'')}</td></tr>`}).join('')+'</table><div class="muted" style="font-size:11.5px;margin-top:6px">* configured but never reached “listening”</div>';

  // config
  if(r&&Object.keys(r.config).length){
    const ch=new Set((r.config_changes||[]).map(c=>c.split(' ')[0]));
    $('config').innerHTML='<div class="cfg">'+Object.entries(r.config).map(([k,v])=>`<div class="${ch.has(k)?'chg':''}"><b>${esc(k)}</b><span>${esc(v)}</span></div>`).join('')+'</div>'+
      (r.config_changes&&r.config_changes.length?`<div class="hint">${r.reload_ts?'Changed by reload at '+tfmt(r.reload_ts):'Changed since previous run'}: ${r.config_changes.map(esc).join(' · ')}</div>`:'')+
      `<div class="muted" style="margin-top:8px;font-size:13px">ambed re-reads ambed.ini every 3 minutes; gain changes apply from the next stream${r.reload_ts?' · last reload '+tfmt(r.reload_ts):''}.</div>`;
  } else $('config').innerHTML='<div class="empty">No Config line in this run</div>';

  renderLog();
  $('foot').textContent=`ambed-dashboard ${S.dash_version} · ${S.lines.toLocaleString()} journal lines read${S.boots?' · '+S.boots+' reboot(s) seen':''}`;
}

function renderLog(){
  const f=$('filter').value.toLowerCase(); const el=$('log');
  const atBottom = el.scrollTop+el.clientHeight >= el.scrollHeight-30;
  const rows=S.raw.filter(x=>!f||(x.msg+' '+x.ident).toLowerCase().includes(f));
  el.innerHTML=rows.map(x=>`<div class="${x.level}"><span class="t">${tfmt(x.ts)}</span> <span class="${x.ident==='systemd'?'sd':'t'}">${esc(x.ident)}${x.pid?'['+esc(x.pid)+']':''}</span> ${esc(x.msg)}</div>`).join('')||'<div class="t">no lines</div>';
  if(atBottom||!el.dataset.init){el.scrollTop=el.scrollHeight;el.dataset.init=1}
}
$('filter').oninput=()=>S&&renderLog();

// ---------- CPU load
function cpuDot(c){const col=c>=90?'var(--critical)':c>=70?'var(--warning)':'var(--good)';
  return `<span style="display:inline-block;width:10px;height:10px;border-radius:50%;background:${col};margin-right:7px;vertical-align:middle"></span>`}
function cpuSub(L){const p=[];
  if(L.ambed_cpu!=null) p.push(`ambed ${L.ambed_cpu.toFixed(0)}%`);
  if(L.load) p.push(`load ${L.load.map(x=>x.toFixed(2)).join(' ')}`);
  if(L.cores) p.push(`${L.cores} cores`);
  return p.join(' · ')}
function drawCpuSpark(L){const el=$('cspark'); if(!el)return; const d=L.cpus||[];
  if(d.length<2){el.innerHTML='';return}
  const W=el.clientWidth||140, H=34, p=2, t0=d[0][0], t1=d[d.length-1][0], lo=0, hi=100;
  const X=t=>p+(W-2*p)*(t-t0)/Math.max(1,t1-t0), Y=v=>H-p-(H-2*p)*(v-lo)/(hi-lo);
  const pts=d.map(x=>X(x[0]).toFixed(1)+','+Y(x[1]).toFixed(1)).join(' ');
  const last=d[d.length-1];
  el.innerHTML=`<svg width="${W}" height="${H}" style="margin-top:4px;display:block" role="img" aria-label="CPU load, last hour"><line x1="${p}" x2="${W-p}" y1="${Y(90)}" y2="${Y(90)}" stroke="var(--warning)" stroke-dasharray="3 3" stroke-width="1" opacity=".6"/><polyline points="${pts}" fill="none" stroke="var(--series-1)" stroke-width="2" stroke-linejoin="round"/>
    <circle cx="${X(last[0])}" cy="${Y(last[1])}" r="3" fill="var(--series-1)" stroke="var(--surface-1)" stroke-width="2"/>
    <rect x="0" y="0" width="${W}" height="${H}" fill="transparent" id="csparkhit"/></svg>`;
  $('csparkhit').onmousemove=e=>{const r=e.target.getBoundingClientRect(); const tt=t0+(t1-t0)*(e.clientX-r.left)/r.width;
    let best=d[0]; for(const x of d) if(Math.abs(x[0]-tt)<Math.abs(best[0]-tt)) best=x;
    showTip(e,`<b>${best[1].toFixed(0)} % CPU</b><br>${new Date(best[0]*1000).toLocaleTimeString([], {hour12:false})}`)};
  $('csparkhit').onmouseleave=hideTip;
}

// ---------- Pi temperature
function tempDot(t){const c=t>=80?'var(--critical)':t>=70?'var(--warning)':'var(--good)';
  return `<span style="display:inline-block;width:10px;height:10px;border-radius:50%;background:${c};margin-right:7px;vertical-align:middle"></span>`}
function tempSub(L){const ts=(L.temps||[]).map(x=>x[1]);
  const th=L.throttled; let s='';
  if(ts.length>1) s=`1 h: ${Math.min(...ts).toFixed(0)}–${Math.max(...ts).toFixed(0)} °C`;
  if(th) s+=(s?' · ':'')+(th.flags.length? 'flags '+th.raw : 'no throttling');
  return s}
function drawTempSpark(L){const el=$('tspark'); if(!el)return; const d=L.temps||[];
  if(d.length<2){el.innerHTML='';return}
  const W=el.clientWidth||140, H=34, p=2, t0=d[0][0], t1=d[d.length-1][0];
  const vs=d.map(x=>x[1]); let lo=Math.min(...vs), hi=Math.max(...vs); if(hi-lo<4){const m=(hi+lo)/2;lo=m-2;hi=m+2}
  const X=t=>p+(W-2*p)*(t-t0)/Math.max(1,t1-t0), Y=v=>H-p-(H-2*p)*(v-lo)/(hi-lo);
  const pts=d.map(x=>X(x[0]).toFixed(1)+','+Y(x[1]).toFixed(1)).join(' ');
  const last=d[d.length-1];
  let warn=''; if(hi>=70&&lo<70)warn=`<line x1="${p}" x2="${W-p}" y1="${Y(70)}" y2="${Y(70)}" stroke="var(--warning)" stroke-dasharray="3 3" stroke-width="1"/>`;
  el.innerHTML=`<svg width="${W}" height="${H}" style="margin-top:4px;display:block" role="img" aria-label="Pi temperature, last hour">${warn}<polyline points="${pts}" fill="none" stroke="var(--series-1)" stroke-width="2" stroke-linejoin="round"/>
    <circle cx="${X(last[0])}" cy="${Y(last[1])}" r="3" fill="var(--series-1)" stroke="var(--surface-1)" stroke-width="2"/>
    <rect x="0" y="0" width="${W}" height="${H}" fill="transparent" id="tsparkhit"/></svg>`;
  $('tsparkhit').onmousemove=e=>{const r=e.target.getBoundingClientRect(); const tt=t0+(t1-t0)*(e.clientX-r.left)/r.width;
    let best=d[0]; for(const x of d) if(Math.abs(x[0]-tt)<Math.abs(best[0]-tt)) best=x;
    showTip(e,`<b>${best[1].toFixed(1)} °C</b><br>${new Date(best[0]*1000).toLocaleTimeString([], {hour12:false})}`)};
  $('tsparkhit').onmouseleave=hideTip;
}

// ---------- tooltip
const tip=$('tip');
function showTip(e,html){tip.innerHTML=html;tip.style.display='block';const w=tip.offsetWidth;
  tip.style.left=Math.min(e.clientX+14,innerWidth-w-8)+'px';tip.style.top=(e.clientY+14)+'px'}
function hideTip(){tip.style.display='none'}

// ---------- timeline (bars, shared axis; rejections stacked on top of opens)
function drawTimeline(){
  const T=S.timeline, n=T.opened.length, el=$('timeline');
  const W=el.clientWidth||900, H=150, pl=28, pb=20, pt=6, iw=W-pl-6, ih=H-pb-pt;
  const tot=T.opened.map((o,i)=>o+T.rejected[i]); const mx=Math.max(2,...tot);
  const step=mx<=5?1:Math.ceil(mx/4); const bw=iw/n;
  let g=''; for(let v=0; v<=mx; v+=step){const y=pt+ih-ih*v/mx;
    g+=`<line x1="${pl}" x2="${W-6}" y1="${y}" y2="${y}" stroke="var(--line)" stroke-width="1"/><text x="${pl-6}" y="${y+4}" text-anchor="end">${v}</text>`}
  let b='';
  for(let i=0;i<n;i++){const x=pl+i*bw+1, w=Math.max(1,bw-2);
    const ho=ih*T.opened[i]/mx, hr=ih*T.rejected[i]/mx; let y=pt+ih;
    if(ho>0){b+=`<rect x="${x}" y="${y-ho}" width="${w}" height="${ho}" rx="${Math.min(2,w/2)}" fill="var(--series-1)"/>`; y-=ho+(hr>0?2:0)}
    if(hr>0){b+=`<rect x="${x}" y="${y-hr}" width="${w}" height="${hr}" rx="${Math.min(2,w/2)}" fill="var(--critical)"/>`}
    b+=`<rect x="${pl+i*bw}" y="${pt}" width="${bw}" height="${ih}" fill="transparent" data-i="${i}"/>`}
  let ax=''; for(let i=0;i<n;i+=15){const t=T.start+i*60;ax+=`<text x="${pl+i*bw}" y="${H-5}">${new Date(t*1000).toLocaleTimeString([], {hour:'2-digit',minute:'2-digit',hour12:false})}</text>`}
  el.innerHTML=`<svg width="${W}" height="${H}" role="img" aria-label="Streams opened and rejected per minute">${g}${b}${ax}</svg>`;
  el.querySelectorAll('rect[data-i]').forEach(rc=>{const i=+rc.dataset.i;
    rc.onmousemove=e=>showTip(e,`<b>${new Date((T.start+i*60)*1000).toLocaleTimeString([], {hour:'2-digit',minute:'2-digit',hour12:false})}</b><br>Opened: ${T.opened[i]}<br>Rejected: ${T.rejected[i]}`);
    rc.onmouseleave=hideTip});
}

// ---------- audio level ladder
function drawLevels(){
  const t=S.last_tuning, el=$('levels');
  if(!t){$('tunN').textContent='Last tuned stream.';el.innerHTML='<div class="empty">No tuning data yet (TUNING_LOG=1 logs it when a stream ends)</div>';return}
  $('tunN').textContent=`Last tuned stream: #${t.stream} · ${tuneLabel(t.input)} in · ${tfmt(t.ts)} · ${t.voice}/${t.frames} voice frames`;
  const W=el.clientWidth||560, rowH=26, pl=160, pr=58, H=t.stages.length*rowH+28, iw=W-pl-pr;
  const lo=-60, hi=0, X=v=>pl+iw*(Math.max(lo,Math.min(hi,v))-lo)/(hi-lo);
  let s=''; for(let v=lo; v<=hi; v+=10){s+=`<line x1="${X(v)}" x2="${X(v)}" y1="0" y2="${H-22}" stroke="var(--line)"/><text x="${X(v)}" y="${H-6}" text-anchor="middle">${v}</text>`}
  if(t.agc){s+=`<line x1="${X(t.agc.target)}" x2="${X(t.agc.target)}" y1="0" y2="${H-22}" stroke="var(--text-secondary)" stroke-dasharray="3 3"/>`}
  t.stages.forEach((st,i)=>{const y=i*rowH+5, h=12;
    const clip=st.clipped>0, hot=st.peak>-3;
    s+=`<text x="${pl-8}" y="${y+10}" text-anchor="end" style="fill:var(--text-primary)">${esc(st.name)}</text>`;
    s+=`<rect x="${pl}" y="${y}" width="${X(st.level)-pl}" height="${h}" rx="3" fill="var(--series-1)"/>`;
    s+=`<rect x="${X(st.peak)-1.5}" y="${y-3}" width="3" height="${h+6}" rx="1.5" fill="${clip?'var(--critical)':hot?'var(--warning)':'var(--text-primary)'}"/>`;
    s+=`<text x="${W-pr+6}" y="${y+10}">${st.level.toFixed(1)}</text>`;
    s+=`<rect x="0" y="${y-4}" width="${W}" height="${rowH}" fill="transparent" data-i="${i}"/>`});
  el.innerHTML=`<div class="legend"><span><i style="background:var(--series-1)"></i>Average level</span><span><i style="background:var(--text-primary);width:3px"></i>Peak</span>${t.agc?'<span><i style="border-left:2px dashed var(--text-secondary);width:2px;border-radius:0"></i>AGC target</span>':''}<span>dBFS</span></div>
    <svg width="${W}" height="${H}" role="img" aria-label="Audio level per processing stage">${s}</svg>`+levelHints(t);
  el.querySelectorAll('rect[data-i]').forEach(rc=>{const st=t.stages[+rc.dataset.i];
    rc.onmousemove=e=>showTip(e,`<b>${esc(st.name)}</b><br>Level ${st.level} dBFS<br>Peak ${st.peak} dBFS<br>Clipped ${st.clipped}%`);rc.onmouseleave=hideTip});
}
function levelHints(t){
  const h=[]; const a=t.agc;
  t.stages.forEach(st=>{if(st.clipped>0)h.push(`<b>${esc(st.name)}</b> clipped ${st.clipped}% — lower that gain.`);
    else if(st.peak>-3)h.push(`<b>${esc(st.name)}</b> peaks at ${st.peak} dBFS — close to clipping.`)});
  if(a){
    if(a.limit_low>50)h.push(`AGC sat at its lowest gain (${a.gain_min} dB) for ${a.limit_low}% of the stream: the input is hotter than AGC_TARGET can pull down. Lower the input gain (${esc(tuneKey(t.input))}_TO_PCM) or raise AGC_CLAMPING.`);
    if(a.limit_high>50)h.push(`AGC sat at its highest gain (+${a.gain_max} dB) for ${a.limit_high}% of the stream: the input is quiet. Raise ${esc(tuneKey(t.input))}_TO_PCM or AGC_CLAMPING.`);
    if(a.limiter>0)h.push(`Limiter engaged ${a.limiter}% of the time.`);
  }
  if(!h.length)return '<div class="hint okh">Levels look fine: nothing clipping and AGC inside its range.</div>';
  return h.map(x=>`<div class="hint">${x}</div>`).join('');
}
function serversTable(){
  const V=S.servers||[], on=V.filter(v=>v.state==='connected').length;
  $('srvN').textContent=V.length?(S.server_tracking?`${on} connected`:`${V.length} seen`):'';
  $('srvDesc').textContent=S.server_tracking?'xlxd servers that keep in touch with this transcoder (keepalive every 5 s, lost after 30 s).'
    :'xlxd servers seen sending streams. This ambed build does not log server connections — add ambed-server-tracking.patch to see them connect and drop.';
  if(!V.length){$('servers').innerHTML='<div class="empty">No xlxd server has contacted this ambed yet</div>';return}
  const st={connected:pill('good','connected'),lost:pill('critical','lost'),waiting:pill('warning','waiting'),active:pill('blue','sending streams'),unknown:pill('','unknown')};
  $('servers').innerHTML='<table><tr><th>Server</th><th>Address</th><th>Status</th><th>Since</th><th>Connects</th><th>Drop-outs</th><th>Streams</th><th>Last stream</th></tr>'+
    V.map(v=>`<tr><td><b>${esc(v.name)}</b></td><td class="mono">${esc(v.ip)}</td><td>${st[v.state]||esc(v.state)}</td>
      <td>${v.since?tfmt(v.since)+' <span class="muted">('+ago(v.since)+')</span>':'<span class="muted">—</span>'}</td>
      <td>${v.connects||'<span class="muted">—</span>'}</td><td>${v.losses?`<b style="color:var(--warning)">${v.losses}</b>`:'0'}</td>
      <td>${v.streams}</td><td>${v.last_stream?ago(v.last_stream):'<span class="muted">never</span>'}</td></tr>`).join('')+'</table>'+
    (V.some(v=>v.state==='waiting')?'<div class="hint">"waiting" = ambed restarted and that server has not checked in again yet (it should within 5 s).</div>':'');
}
function outsHtml(outs){
  if(!outs||!outs.length)return '<span class="muted">—</span>';
  return outs.map((o,i)=>o?esc(o):`<span class="muted" title="Output slot ${i+1} not requested by xlxd">Out${i+1} none</span>`).join(', ');
}
function gain(v){if(v==null)return '<span class="muted">not set</span>';const n=parseFloat(v);return `<span class="mono">${n>0?'+':''}${esc(v)} dB</span>`}
function modesTable(){
  const M=S.modes||[]; const r=S.run;
  const busy={}; S.active.forEach(s=>{busy[s.codec_in]=(busy[s.codec_in]||0)+1});
  $('modes').innerHTML='<div class="scroll" style="max-height:none"><table><tr><th>Mode</th><th>Codec</th><th>Vocoder</th><th>Input gain</th><th>Output gain</th><th>Streams in</th><th>Sent out</th><th>Last input</th><th>Status</th></tr>'+
    M.map(m=>{let st;
      if(busy[m.name]) st=pill('blue',busy[m.name]+' active');
      else if(!m.configured) st=pill('warning','not in config');
      else if(m.in||m.out) st=pill('good','in use');
      else st=pill('','configured, unused');
      return `<tr><td><b>${esc(m.name)}</b></td><td>${esc(m.codec)}</td><td class="muted">${esc(m.vocoder)}</td>
      <td>${gain(m.in_gain)} <span class="muted" style="font-size:11px">${esc(m.key)}_TO_PCM</span></td>
      <td>${gain(m.out_gain)} <span class="muted" style="font-size:11px">PCM_TO_${esc(m.key)}</span></td>
      <td>${m.in}</td><td>${m.out}</td><td>${m.last?ago(m.last):'<span class="muted">never</span>'}</td><td>${st}</td></tr>`}).join('')+'</table></div>'+
    (()=>{const t=M.find(m=>m.name==='TETRA');
      return t&&t.configured&&!t.in&&!t.out?'<div class="hint">TETRA (ACELP) is configured but xlxd has not asked for it yet — stream requests still arrive with an empty fourth output slot (Out4=0).</div>':''})();
}
const TUNE_LABEL={DSTAR:'D-Star',ACELP:'TETRA'};
const TUNE_KEY={TETRA:'ACELP','D-STAR':'DSTAR'};
function tuneKey(inp){return TUNE_KEY[String(inp).toUpperCase()]||String(inp).toUpperCase()}
function tuneLabel(inp){return TUNE_LABEL[String(inp).toUpperCase()]||inp}
function tuningTable(){
  const all=S.history.filter(s=>s.tuning&&s.tuning.stages.length), SHOW=12, rows=all.slice(0,SHOW);
  $('tunhN').textContent=all.length>SHOW?`last ${SHOW} of ${all.length}`:(all.length?`${all.length}`:'');
  if(!rows.length){$('tunhist').innerHTML='<div class="empty">No tuned streams yet</div>';return}
  const get=(t,n)=>t.stages.find(x=>x.name.startsWith(n));
  $('tunhist').innerHTML='<table><tr><th>#</th><th>Time</th><th>In</th><th>Decoded</th><th>After AGC</th><th>AGC gain</th><th>At min gain</th><th>Worst out peak</th><th>Clip</th></tr>'+
    rows.map(s=>{const t=s.tuning, d=get(t,'decoded'), a=get(t,'after AGC');
      const outs=t.stages.filter(x=>x.name.startsWith('PCM_TO')); const wp=outs.reduce((m,x)=>x.peak>m.peak?x:m,{peak:-99,name:''});
      const clip=t.stages.reduce((m,x)=>Math.max(m,x.clipped),0);
      return `<tr><td data-l="#">${s.id}</td><td data-l="Time">${tfmt(s.open_ts)}</td><td data-l="In">${esc(tuneLabel(t.input))}</td><td data-l="Decoded">${d?d.level.toFixed(1):'—'}</td><td data-l="After AGC">${a?a.level.toFixed(1):'—'}</td>
      <td data-l="AGC gain">${t.agc?t.agc.gain_avg.toFixed(1)+' dB':'—'}</td><td data-l="At min gain">${t.agc?(t.agc.limit_low>50?`<b style="color:var(--warning)">${t.agc.limit_low}%</b>`:t.agc.limit_low+'%'):'—'}</td>
      <td data-l="Peak out">${wp.name?`<span>${wp.peak.toFixed(1)} <span class="muted">${esc(tuneLabel(wp.name.replace('PCM_TO_','').split(' ')[0]))}</span></span>`:'—'}</td>
      <td data-l="Clip">${clip>0?pill('critical',clip+'%'):'0%'}</td></tr>`}).join('')+'</table>';
}

// tick live durations every second without refetching
function tickClock(){const d=new Date();$('clock').textContent=d.toLocaleTimeString([], {hour12:false});
  $('cdate').textContent=d.toLocaleDateString([], {weekday:'short',day:'2-digit',month:'short',year:'numeric'})}
tickClock(); setInterval(tickClock,1000);
setInterval(()=>{if(!S||S.mode!=='journal')return;document.querySelectorAll('[data-open]').forEach(e=>e.textContent=dur(now()-(+e.dataset.open)))},1000);
addEventListener('resize',()=>S&&(drawTimeline(),drawLevels()));
load(); setInterval(()=>{if(!S||S.mode==='journal')load()},2000);
</script></body></html>
"""

if __name__ == "__main__":
    main()
