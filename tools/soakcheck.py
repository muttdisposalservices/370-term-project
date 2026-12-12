#!/usr/bin/env python3
"""Drive a soak run of the systemd-managed daemons and check its journal.

Ungraded helper. The graded log is the journal the daemons and systemd write;
this tool never writes to it. It restarts the units (so the startup is in the
window), samples liveness, RSS, fds and ctld's GET_METERS, injects one fault,
then saves the journal for the window and checks it against the soak
requirements: timestamped startup, heartbeat at least hourly (liveness, RSS,
cumulative counts), the fault's detection / degradation / recovery, and an
orderly end. It also fails on audiod xruns after startup (--xrun-max) and on
any kernel RCU stall, from a separate kernel.log (ARCHIVE.md/BringUpNeeds.md §6-8). Its
own observations go to report.txt, kept apart from the journal.

    sudo python3 tools/soakcheck.py --duration 3600                   (make soakcheck)
    sudo python3 tools/soakcheck.py --duration 172800 --out soak48    (the real run)
    sudo python3 tools/soakcheck.py --fault unplug --fault-at 600     (operator unplugs)
    python3 tools/soakcheck.py --check-log soak48/journal.log \\
        --check-kernel-log soak48/kernel.log                          (offline, no root)

Heartbeat contract the daemons must log, at least every --hb-max seconds and
within 60 s of each start:
    heartbeat uptime=<s> rss_kb=<n> <counter>=<n> [<counter>=<n> ...]

Exit: 0 every check passed, 1 a check failed, 2 could not run.
"""
import argparse
import datetime
import os
import re
import socket
import subprocess
import sys
import time

UNITS = ("audiod", "analyzerd", "ctld")
SOCKET = "/run/ctld/ctld.sock"
FAULT_UNIT = "audiod"
START_HB_S = 60          # CLAUDE.md: heartbeat within 60 s of start
MUTE_LIVE = 2            # src/common/mutegate.h

# The first line each daemon logs at startup.
STARTUP = {
    "audiod": "shm ready, gen",           # src/audio/main.c setup_shm
    "analyzerd": "mic curve:",            # analysis/main.c main
    "ctld": "listening on",               # src/ctl/main.c
}
# Lines that show the peers noticing audiod's restart (state reset/reattach).
DEGRADE = {
    "analyzerd": ("audiod restarted (ring gen",          # analysis/main.c drain
                  "coeff block re-initialised"),         # analysis/main.c publish
    "ctld": ("param block re-initialised",),             # src/ctl/main.c publish_param
}
# analyzerd's daemon-side view of the outage (analysis/main.c peer_log,
# src/common/peerwatch.h).
PEER = "analyzerd"
PEER_DOWN = "audiod down:"
PEER_BACK = "audiod back after"
PEER_LEAD_S = 2   # the peer may log DOWN just before the fault line lands
RECOVER = "mute state 2"                  # src/audio/main.c watchdog, LIVE
STALL = "RT thread stalled"               # src/audio/main.c watchdog, the EMERG
# Kernel RCU stall reports: "rcu_preempt self-detected stall on CPU" and
# "rcu_preempt detected stalls on CPUs/tasks" (ARCHIVE.md/BringUpNeeds.md §6, §8). On
# this kernel audiod's RT thread can starve rcuc/3 into one; unit journals
# never carry it, so it is read from `journalctl -k`.
KERNEL = "kernel"
RCU_STALL_RE = re.compile(r"\brcu_\w+ (?:self-)?detected stalls?\b")
RCU_WHO_RE = re.compile(r"\bCPU: \d+\b.*\bComm: \S+")
XRUNS = "xruns"                           # audiod heartbeat counter

HB_RE = re.compile(r"^heartbeat\b.*\buptime=(\d+)s?\b.*\brss_kb=(\d+)\b")
KV_RE = re.compile(r"\b([A-Za-z_]\w*)=(\d+)\b")
LINE_RE = re.compile(r"^(\S+)\s+\S+\s+([^\s\[:]+)(?:\[(\d+)\])?:\s?(.*)$")
UNIT_MSG_RE = re.compile(r"^([\w@.-]+)\.service: (.*)$")
EXIT_RE = re.compile(r"Main process exited, code=(\w+), status=(\S+)")
# METERS fields in order (ctldproto.h). get_meters() also accepts a 10th,
# bypass, now that ctld_proto_fmt_meters appends it.
METERS = ("peak_source", "peak_system", "peak_out", "gain_min", "xruns",
          "heartbeat", "mute_state", "mute_reason", "window")


def log(msg):
    print(f"-- {msg}", flush=True)


def err(msg):
    print(msg, file=sys.stderr, flush=True)


# --------------------------------------------------------------- journal ---

class Entry:
    __slots__ = ("ts", "unit", "systemd", "msg")

    def __init__(self, ts, unit, systemd, msg):
        self.ts, self.unit, self.systemd, self.msg = ts, unit, systemd, msg


def parse_ts(s):
    """short-iso-precise timestamp to an aware datetime, or None."""
    s = s.replace("Z", "+00:00")
    s = re.sub(r"([+-]\d\d)(\d\d)$", r"\1:\2", s)   # 3.9 needs +HH:MM
    try:
        ts = datetime.datetime.fromisoformat(s)
    except ValueError:
        return None
    return ts if ts.tzinfo else ts.replace(tzinfo=datetime.timezone.utc)


def parse_journal(text, units):
    """Entries for our units from `journalctl -o short-iso-precise` text."""
    out = []
    for raw in text.splitlines():
        if raw.startswith("-- "):
            continue                    # "-- Boot ...", "-- No entries --"
        m = LINE_RE.match(raw)
        if not m:
            continue
        ts = parse_ts(m.group(1))
        ident, msg = m.group(2), m.group(4)
        if ts is None:
            continue
        if ident in units:
            if msg.startswith(ident + ": "):
                msg = msg[len(ident) + 2:]      # logmsg's own "<name>: "
            out.append(Entry(ts, ident, False, msg))
        elif ident == "systemd":
            u = UNIT_MSG_RE.match(msg)
            if u and u.group(1) in units:
                out.append(Entry(ts, u.group(1), True, u.group(2)))
            else:
                for name in units:      # "Started audiod.service - ..."
                    if f"{name}.service" in msg:
                        out.append(Entry(ts, name, True, msg))
                        break
    return out


def parse_kernel(text):
    """(ts, msg) for each kernel line of `journalctl -k -o short-iso-precise`."""
    out = []
    for raw in text.splitlines():
        if raw.startswith("-- "):
            continue
        m = LINE_RE.match(raw)
        if not m or m.group(2) != KERNEL:
            continue
        ts = parse_ts(m.group(1))
        if ts is not None:
            out.append((ts, m.group(4)))
    return out


def heartbeat(e):
    """(uptime, rss_kb, {counter: n}) for a heartbeat line, or None."""
    if e.systemd:
        return None
    m = HB_RE.match(e.msg)
    if not m:
        return None
    counters = {k: int(v) for k, v in KV_RE.findall(e.msg)
                if k not in ("uptime", "rss_kb", "fds")}  # gauges, not event counts
    return int(m.group(1)), int(m.group(2)), counters


def fault_events(entries, mode):
    """Entries that mark an injected fault on FAULT_UNIT."""
    out = []
    for e in entries:
        if e.unit != FAULT_UNIT:
            continue
        if mode == "kill" and e.systemd and "status=9/KILL" in e.msg:
            out.append(e)
        elif mode == "unplug" and not e.systemd and \
                e.msg.startswith("RT thread exit 10"):
            out.append(e)
    return out


def fmt_ts(ts):
    return ts.isoformat(timespec="seconds")


# ---------------------------------------------------------------- checks ---

def check_startup(entries, units):
    res = []
    for u in units:
        first = next((e for e in entries if e.unit == u and not e.systemd
                      and e.msg.startswith(STARTUP[u])), None)
        if first:
            res.append((True, "startup", f"{u} at {fmt_ts(first.ts)}: {first.msg}"))
        else:
            res.append((False, "startup", f"{u}: no '{STARTUP[u]}' line"))
    return res


def check_heartbeat(entries, units, hb_max, end):
    res = []
    for u in units:
        hbs = [(e, heartbeat(e)) for e in entries if e.unit == u]
        hbs = [(e, h) for e, h in hbs if h]
        starts = [e.ts for e in entries if e.unit == u and not e.systemd
                  and e.msg.startswith(STARTUP[u])]
        if not hbs:
            res.append((False, "heartbeat", f"{u}: no heartbeat lines "
                        f"(expected 'heartbeat uptime=<s> rss_kb=<n> <counter>=<n>')"))
            continue
        problems = []
        no_count = sum(1 for _, h in hbs if not h[2])
        if no_count:
            problems.append(f"{no_count} without a cumulative counter")
        for s in starts:
            if not any(s <= e.ts <= s + datetime.timedelta(seconds=START_HB_S)
                       for e, _ in hbs):
                problems.append(f"none within {START_HB_S}s of start at {fmt_ts(s)}")
        times = ([starts[0]] if starts else []) + [e.ts for e, _ in hbs] + [end]
        gap = max((b - a).total_seconds() for a, b in zip(times, times[1:]))
        if gap > hb_max:
            problems.append(f"max gap {gap:.0f}s > {hb_max}s")
        last = hbs[-1][1]
        detail = (f"{u}: {len(hbs)} lines, max gap {gap:.0f}s, last rss_kb="
                  f"{last[1]} {' '.join(f'{k}={v}' for k, v in last[2].items())}")
        if problems:
            res.append((False, "heartbeat", f"{detail}; " + "; ".join(problems)))
        else:
            res.append((True, "heartbeat", detail))
    return res


def check_fault(entries, units, mode, end):
    if mode == "none":
        return [(None, "fault", "--fault none: no fault checked; this run is "
                 "not a complete soak deliverable")]
    events = fault_events(entries, mode)
    if not events:
        what = "systemd 'status=9/KILL'" if mode == "kill" else \
            "audiod 'RT thread exit 10'"
        return [(False, "fault-detect", f"no {what} line for {FAULT_UNIT}")]
    res = []
    for i, ev in enumerate(events):
        stop = events[i + 1].ts if i + 1 < len(events) else end
        after = [e for e in entries if ev.ts <= e.ts <= stop]
        tag = f"fault {i + 1} at {fmt_ts(ev.ts)}"
        lead = ev.ts - datetime.timedelta(seconds=PEER_LEAD_S)
        down = None
        if PEER in units:
            down = next((e for e in entries if lead <= e.ts <= stop and e.unit == PEER
                         and not e.systemd and e.msg.startswith(PEER_DOWN)), None)
            if not down:
                res.append((False, "fault-detect", f"{tag}: {ev.unit}: {ev.msg}; "
                            f"no '{PEER_DOWN}' from {PEER}"))
        if down or PEER not in units:
            peer = (f"; {PEER} {(down.ts - ev.ts).total_seconds():+.1f}s: {down.msg}"
                    if down else "")
            res.append((True, "fault-detect", f"{tag}: {ev.unit}: {ev.msg}{peer}"))
        for u, needles in DEGRADE.items():
            if u not in units:
                continue
            hit = next((e for e in after if e.unit == u and not e.systemd
                        and any(e.msg.startswith(n) for n in needles)), None)
            if hit:
                res.append((True, "fault-degrade", f"{tag}: {u} +"
                            f"{(hit.ts - ev.ts).total_seconds():.1f}s: {hit.msg}"))
            else:
                res.append((False, "fault-degrade", f"{tag}: {u}: none of "
                            f"{', '.join(repr(n) for n in needles)}"))
        rec = next((e for e in after if e.unit == FAULT_UNIT and not e.systemd
                    and e.msg.startswith(RECOVER)), None)
        if not rec:
            res.append((False, "fault-recover", f"{tag}: no '{RECOVER}' from "
                        f"{FAULT_UNIT}"))
            continue
        missing = [u for u in units
                   if not any(e.unit == u and e.ts >= rec.ts and heartbeat(e)
                              for e in after)]
        detail = (f"{tag}: {FAULT_UNIT} live +"
                  f"{(rec.ts - ev.ts).total_seconds():.1f}s")
        problems = []
        if PEER in units:
            back = next((e for e in after if e.unit == PEER and not e.systemd
                         and e.msg.startswith(PEER_BACK)), None)
            if back:
                detail += f"; {PEER}: {back.msg}"
            else:
                problems.append(f"no '{PEER_BACK}' from {PEER}")
        if missing:
            problems.append(f"no heartbeat after recovery from {', '.join(missing)}")
        if problems:
            res.append((False, "fault-recover", f"{detail}; " + "; ".join(problems)))
        else:
            res.append((True, "fault-recover", f"{detail}; every unit heartbeat "
                        f"after recovery"))
    return res


def check_end(entries, units, mode, live):
    problems = []
    stalls = [e for e in entries if e.unit == FAULT_UNIT and STALL in e.msg]
    if stalls:
        problems.append(f"{len(stalls)} '{STALL}' (EMERG) lines")
    expected = "9/KILL" if mode == "kill" else "10/" if mode == "unplug" else None
    for e in entries:
        m = EXIT_RE.search(e.msg) if e.systemd else None
        if not m or m.group(2) == "0/SUCCESS":
            continue
        if e.unit == FAULT_UNIT and expected and m.group(2).startswith(expected):
            continue
        problems.append(f"unplanned exit {e.unit} at {fmt_ts(e.ts)}: {m.group(0)}")
    if live:
        for u in units:
            st = live["state"].get(u, {})
            if st.get("ActiveState") != "active":
                problems.append(f"{u} {st.get('ActiveState', 'unknown')} at end")
        if mode == "kill" and live["restarts"] != live["faults"]:
            problems.append(f"{FAULT_UNIT} NRestarts +{live['restarts']}, "
                            f"{live['faults']} fault(s) injected")
        if live.get("interrupted"):
            problems.append("run interrupted before --duration")
    if problems:
        return [(False, "orderly-end", "; ".join(problems))]
    return [(True, "orderly-end", "no stalls, no unplanned exits" +
             (", every unit active" if live else ""))]


def rss_trend(entries, units):
    out = []
    for u in units:
        rss = [(e.ts, heartbeat(e)[1]) for e in entries if e.unit == u and heartbeat(e)]
        if rss:
            out.append(f"{u}: rss_kb first {rss[0][1]} last {rss[-1][1]} "
                       f"max {max(r for _, r in rss)} over {len(rss)} heartbeats")
        else:
            out.append(f"{u}: no heartbeat rss_kb")
    return out


def check_kernel(kernel):
    """kernel: parse_kernel() output, None if no kernel log was given, or a
    string saying why it couldn't be read."""
    if kernel is None:
        return [(None, "kernel-rcu", "no kernel log (--check-kernel-log); RCU "
                 "stalls not checked")]
    if isinstance(kernel, str):
        return [(False, "kernel-rcu", f"kernel log unavailable: {kernel}")]
    stalls = [(ts, msg) for ts, msg in kernel if RCU_STALL_RE.search(msg)]
    if not stalls:
        return [(True, "kernel-rcu", f"no RCU stalls in {len(kernel)} kernel lines")]
    first = stalls[0][0]
    who = next((msg for ts, msg in kernel if ts >= first and RCU_WHO_RE.search(msg)),
               None)
    detail = f"{len(stalls)} RCU stall lines, first at {fmt_ts(first)}"
    if who:
        detail += f"; {RCU_WHO_RE.search(who).group(0)}"
    return [(False, "kernel-rcu", detail)]


def check_xruns(entries, units, xrun_max):
    """audiod's heartbeat xruns= growth, per instance. Each start's counter
    begins at 0, and startup xruns before its first heartbeat aren't counted;
    a startup line, uptime going back or the counter dropping starts a new
    instance."""
    if FAULT_UNIT not in units:
        return []
    growth = worst = n = 0
    instances = 0
    prev = None
    for e in entries:
        if e.unit != FAULT_UNIT or e.systemd:
            continue
        if e.msg.startswith(STARTUP[FAULT_UNIT]):
            prev = None
            continue
        h = heartbeat(e)
        if not h or XRUNS not in h[2]:
            continue
        n += 1
        if prev is None or h[0] < prev[0] or h[2][XRUNS] < prev[2][XRUNS]:
            instances += 1
        else:
            d = h[2][XRUNS] - prev[2][XRUNS]
            growth += d
            worst = max(worst, d)
        prev = h
    if n == 0:
        return [(False, "xruns", f"{FAULT_UNIT}: no heartbeat with {XRUNS}=")]
    detail = (f"{FAULT_UNIT}: +{growth} after each start's first heartbeat "
              f"({n} heartbeats, {instances} instance(s)), worst +{worst} between "
              f"heartbeats; limit {xrun_max}")
    return [(growth <= xrun_max, "xruns", detail)]


def run_checks(entries, units, mode, hb_max, end, live=None, kernel=None,
               xrun_max=0):
    res = check_startup(entries, units)
    res += check_heartbeat(entries, units, hb_max, end)
    res += check_fault(entries, units, mode, end)
    res += check_end(entries, units, mode, live)
    res += check_xruns(entries, units, xrun_max)
    res += check_kernel(kernel)
    return res


def verdict_lines(res):
    word = {True: "PASS", False: "FAIL", None: "SKIP"}
    return [f"{word[ok]} {name}: {detail}" for ok, name, detail in res]


# ------------------------------------------------------------------ live ---

def run(cmd, timeout=30):
    """stdout of cmd, or None (logged) if it failed."""
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        err(f"{' '.join(cmd)}: {e}")
        return None
    if p.returncode != 0:
        err(f"{' '.join(cmd)}: exit {p.returncode}: {p.stderr.strip()}")
        return None
    return p.stdout


def unit_state(u):
    out = run(["systemctl", "show", "-p", "MainPID,ActiveState,NRestarts",
               f"{u}.service"])
    if out is None:
        return {}
    return dict(l.split("=", 1) for l in out.splitlines() if "=" in l)


def proc_rss_kb(pid):
    try:
        with open(f"/proc/{pid}/status") as f:
            for l in f:
                if l.startswith("VmRSS:"):
                    return int(l.split()[1])
    except (OSError, ValueError, IndexError):
        pass
    return None


def proc_fds(pid):
    try:
        return len(os.listdir(f"/proc/{pid}/fd"))
    except OSError:
        return None


def get_meters(path):
    """GET_METERS reply as a dict, or None."""
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.settimeout(2)
            s.connect(path)
            s.sendall(b"GET_METERS\n")
            buf = b""
            while b"\n" not in buf and len(buf) < 4096:
                chunk = s.recv(4096)
                if not chunk:
                    break
                buf += chunk
    except OSError as e:
        err(f"{path}: {e.strerror or e}")
        return None
    toks = buf.decode("ascii", "replace").split()
    if toks and toks[0] == "METERS" and len(toks) == len(METERS) + 2:
        names = METERS + ("bypass",)
    elif toks and toks[0] == "METERS" and len(toks) == len(METERS) + 1:
        names = METERS
    else:
        err(f"{path}: unexpected reply {buf[:80]!r}")
        return None
    try:
        vals = [float(t) for t in toks[1:]]
    except ValueError:
        err(f"{path}: unparsable reply {buf[:80]!r}")
        return None
    return dict(zip(names, vals))


class Soak:
    def __init__(self, args):
        self.a = args
        self.rows = []
        self.timeline = []
        self.prev_m = None
        self.xrun_carry = 0
        self.state = "before"
        self.t_inject = self.old_pid = None
        self.pid_changed = False
        self.faults = 0
        self.failed_recovery = False
        self.told_replug = False

    def note(self, t, msg):
        line = f"t+{t:7.1f}s {msg}"
        self.timeline.append(line.replace("\a", ""))
        log(line)

    def sample(self, t):
        st = {u: unit_state(u) for u in self.a.units}
        row = {"t": t, "units": {}}
        for u, s in st.items():
            pid = s.get("MainPID", "0")
            live = pid not in ("", "0")
            row["units"][u] = (pid, s.get("ActiveState", "?"),
                               proc_rss_kb(pid) if live else None,
                               proc_fds(pid) if live else None)
        m = get_meters(self.a.socket)
        adv = False
        if m:
            if self.prev_m:
                if m["heartbeat"] < self.prev_m["heartbeat"]:   # audiod new gen
                    self.xrun_carry += int(self.prev_m["xruns"])
                adv = m["heartbeat"] != self.prev_m["heartbeat"]
            row["meters"] = (int(m["heartbeat"]), self.xrun_carry + int(m["xruns"]),
                             int(m["mute_state"]))
        else:
            row["meters"] = None
        self.prev_m = m or self.prev_m
        self.rows.append(row)
        return st, m, adv

    def inject(self, t, st):
        self.old_pid = st.get(FAULT_UNIT, {}).get("MainPID")
        self.t_inject = t
        self.faults += 1
        if self.a.fault == "kill":
            self.note(t, f"inject: systemctl kill -s KILL {FAULT_UNIT} "
                      f"(pid {self.old_pid})")
            run(["systemctl", "kill", "-s", "KILL", f"{FAULT_UNIT}.service"])
        else:
            self.note(t, f"inject: UNPLUG the UMC202HD now; replug at t+"
                      f"{t + self.a.outage:.0f}s ({self.a.outage}s outage)\a")
        self.state = "injected"

    def step(self, t, st, m, adv):
        """Fault state machine, run after each sample."""
        a = self.a
        if self.state == "before" and a.fault != "none" and t >= a.fault_at:
            self.inject(t, st)
            return
        fs = st.get(FAULT_UNIT, {})
        pid, active = fs.get("MainPID"), fs.get("ActiveState") == "active"
        if self.state == "injected":
            gone = pid != self.old_pid or not active
            if gone or (m and not adv):
                self.pid_changed = gone
                self.note(t, f"detect: {FAULT_UNIT} pid {pid} "
                          f"{fs.get('ActiveState')}, METERS heartbeat "
                          f"{'frozen' if m and not adv else 'n/a'}")
                self.state = "detected"
        elif self.state == "detected":
            if a.fault == "unplug" and t - self.t_inject >= a.outage and \
                    not self.told_replug:
                self.told_replug = True
                self.note(t, "REPLUG the UMC202HD now\a")
            self.pid_changed = self.pid_changed or pid != self.old_pid
            if active and self.pid_changed and adv and m and \
                    int(m["mute_state"]) == MUTE_LIVE:
                self.note(t, f"recover: {FAULT_UNIT} pid {pid} live, heartbeat "
                          f"advancing, {t - self.t_inject:.1f}s after inject")
                self.state = "done"
        if self.state in ("injected", "detected"):
            limit = a.recover_timeout + (a.outage if a.fault == "unplug" else 0)
            if t - self.t_inject > limit:
                self.note(t, f"FAIL: no recovery within {limit}s of inject")
                self.failed_recovery = True
                self.state = "failed"

    def loop(self, t0):
        a = self.a
        while True:
            t = time.monotonic() - t0
            if t >= a.duration:
                return
            st, m, adv = self.sample(t)
            self.step(t, st, m, adv)
            fast = self.state in ("injected", "detected") or \
                (self.state == "before" and a.fault != "none"
                 and a.fault_at - t < a.poll)
            nxt = 1.0 if fast else a.poll
            time.sleep(max(0.0, min(nxt, a.duration - t)))


def report(path, args, soak, start_wall, res, trend):
    with open(path, "w") as f:
        f.write("soakcheck report (checker output; not part of the graded journal)\n")
        f.write(f"start {fmt_ts(start_wall)}  duration {args.duration}s  "
                f"fault {args.fault} at {args.fault_at}s  units "
                f"{' '.join(args.units)}\n\n== verdicts\n")
        f.write("\n".join(verdict_lines(res)) + "\n\n== rss from heartbeat lines\n")
        f.write("\n".join(trend) + "\n\n== fault timeline (observer)\n")
        f.write("\n".join(soak.timeline or ["(none)"]) + "\n")
        f.write("\n== resources (observer samples)\n")
        for u in args.units:
            rss = [r["units"][u][2] for r in soak.rows if r["units"][u][2] is not None]
            fds = [r["units"][u][3] for r in soak.rows if r["units"][u][3] is not None]
            if rss:
                f.write(f"{u}: rss_kb first {rss[0]} last {rss[-1]} max {max(rss)}")
                f.write(f"; fds first {fds[0]} last {fds[-1]} max {max(fds)}\n"
                        if fds else "; fds n/a\n")
            else:
                f.write(f"{u}: no samples\n")
        f.write("\n== samples: t  per unit pid/state/rss_kb/fds  "
                "| heartbeat xruns(cumulative) mute\n")
        for r in soak.rows:
            us = "  ".join(f"{u}:{p}/{s}/{rss}/{fd}"
                           for u, (p, s, rss, fd) in r["units"].items())
            ms = " ".join(map(str, r["meters"])) if r["meters"] else "no meters"
            f.write(f"{r['t']:9.1f}  {us}  | {ms}\n")


def live_run(args):
    if os.geteuid() != 0:
        err("soakcheck: needs root (systemctl kill, ctld.sock is 0660 dspunit, "
            "/proc/<pid>/fd); use sudo, or --check-log for a saved journal")
        return 2
    limit = args.fault_at + args.recover_timeout + \
        (args.outage if args.fault == "unplug" else 0)
    if args.fault != "none" and limit >= args.duration:
        err(f"soakcheck: fault at {args.fault_at}s + recovery window ends at "
            f"{limit}s, not inside --duration {args.duration}s")
        return 2
    for u in args.units:
        if unit_state(u).get("ActiveState") in (None, ""):
            err(f"soakcheck: {u}.service: not found")
            return 2
    try:
        os.makedirs(args.out)
    except OSError as e:
        err(f"{args.out}: {e.strerror}")
        return 2

    start_wall = datetime.datetime.now(datetime.timezone.utc)
    since = f"@{int(start_wall.timestamp())}"
    soak = Soak(args)
    interrupted = False
    if not args.no_restart:
        log(f"restarting {' '.join(args.units)}")
        if run(["systemctl", "restart"] + [f"{u}.service" for u in args.units],
               timeout=60) is None:
            return 2
    t0 = time.monotonic()
    base = {u: int(unit_state(u).get("NRestarts", "0") or 0) for u in args.units}
    log(f"soaking {args.duration}s from {fmt_ts(start_wall)}; output in {args.out}")
    try:
        soak.loop(t0)
    except KeyboardInterrupt:
        interrupted = True
        log("interrupted: collecting the journal so far")

    end_state = {u: unit_state(u) for u in args.units}
    end_wall = datetime.datetime.now(datetime.timezone.utc)
    text = run(["journalctl", "--no-pager", "-o", "short-iso-precise",
                "--since", since] + [a for u in args.units for a in ("-u", u)],
               timeout=300)
    if text is None:
        return 2
    jpath = os.path.join(args.out, "journal.log")
    try:
        with open(jpath, "w") as f:
            f.write(text)
    except OSError as e:
        err(f"{jpath}: {e.strerror}")
        return 2

    # Separate call: -k with -u would AND the matches and return nothing.
    # Kept apart from journal.log, which holds only the units' own lines.
    kpath = os.path.join(args.out, "kernel.log")
    ktext = run(["journalctl", "--no-pager", "-o", "short-iso-precise", "-k",
                 "--since", since], timeout=300)
    if ktext is None:
        kernel = "journalctl -k failed (see stderr)"
    else:
        try:
            with open(kpath, "w") as f:
                f.write(ktext)
        except OSError as e:
            err(f"{kpath}: {e.strerror}")
            return 2
        kernel = parse_kernel(ktext)

    entries = parse_journal(text, args.units)
    live = {
        "state": end_state,
        "restarts": int(end_state[FAULT_UNIT].get("NRestarts", "0") or 0)
        - base.get(FAULT_UNIT, 0) if FAULT_UNIT in args.units else 0,
        "faults": soak.faults,
        "interrupted": interrupted,
    }
    res = run_checks(entries, args.units, args.fault, args.hb_max, end_wall, live,
                     kernel, args.xrun_max)
    if args.fault != "none" and soak.faults == 0:
        res.append((False, "fault-inject", "no fault was injected"))
    if soak.failed_recovery:
        res.append((False, "fault-recover", "observer: no recovery in time "
                    "(see timeline)"))
    trend = rss_trend(entries, args.units)
    rpath = os.path.join(args.out, "report.txt")
    try:
        report(rpath, args, soak, start_wall, res, trend)
    except OSError as e:
        err(f"{rpath}: {e.strerror}")
        return 2
    for l in verdict_lines(res):
        print(l)
    log(f"journal {jpath}, kernel {kpath}, report {rpath}")
    return 1 if any(ok is False for ok, _, _ in res) else 0


def check_log(args):
    try:
        with open(args.check_log) as f:
            text = f.read()
    except OSError as e:
        err(f"{args.check_log}: {e.strerror}")
        return 2
    entries = parse_journal(text, args.units)
    if not entries:
        err(f"{args.check_log}: no journal lines for {' '.join(args.units)} "
            f"(expected journalctl -o short-iso-precise)")
        return 2
    kernel = None
    if args.check_kernel_log:
        try:
            with open(args.check_kernel_log) as f:
                kernel = parse_kernel(f.read())
        except OSError as e:
            err(f"{args.check_kernel_log}: {e.strerror}")
            return 2
    res = run_checks(entries, args.units, args.fault, args.hb_max, entries[-1].ts,
                     kernel=kernel, xrun_max=args.xrun_max)
    for l in verdict_lines(res) + [f"-- {t}" for t in rss_trend(entries, args.units)]:
        print(l)
    log(f"{len(entries)} lines, {fmt_ts(entries[0].ts)} to {fmt_ts(entries[-1].ts)}")
    return 1 if any(ok is False for ok, _, _ in res) else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--duration", type=int, default=3600, metavar="S",
                    help="seconds to soak after startup (default 3600)")
    ap.add_argument("--units", nargs="+", default=list(UNITS), metavar="UNIT",
                    choices=UNITS, help="units to watch (default all three)")
    ap.add_argument("--socket", default=SOCKET, metavar="PATH",
                    help=f"ctld socket for GET_METERS (default {SOCKET})")
    ap.add_argument("--fault", choices=("kill", "unplug", "none"), default="kill",
                    help="kill: systemctl kill -s KILL audiod; unplug: prompt the "
                         "operator to pull the UMC202HD (default kill)")
    ap.add_argument("--fault-at", type=int, metavar="S",
                    help="seconds into the run to inject (default duration/3)")
    ap.add_argument("--outage", type=int, default=600, metavar="S",
                    help="unplug: seconds before the replug prompt (default 600)")
    ap.add_argument("--recover-timeout", type=int, default=60, metavar="S",
                    help="seconds from fault end to recovery (default 60)")
    ap.add_argument("--poll", type=int, default=10, metavar="S",
                    help="sample interval (default 10)")
    ap.add_argument("--hb-max", type=int, default=3600, metavar="S",
                    help="largest heartbeat gap allowed (default 3600)")
    ap.add_argument("--no-restart", action="store_true",
                    help="don't restart the units first (startup may then fall "
                         "outside the window)")
    ap.add_argument("--out", metavar="DIR",
                    help="output directory (default soak-<UTC time>)")
    ap.add_argument("--check-log", metavar="FILE",
                    help="only check a saved journalctl -o short-iso-precise log")
    ap.add_argument("--check-kernel-log", metavar="FILE",
                    help="with --check-log: a saved journalctl -k -o "
                         "short-iso-precise log to check for RCU stalls")
    ap.add_argument("--xrun-max", type=int, default=0, metavar="N",
                    help="audiod xruns allowed after each start's first "
                         "heartbeat (default 0, the soak target)")
    ap.add_argument("--bin-dir", metavar="DIR",
                    help="ignored: the run uses the installed systemd units")
    args = ap.parse_args()

    if args.fault_at is None:
        args.fault_at = args.duration // 3
    if min(args.duration, args.poll, args.hb_max) <= 0 or args.fault_at < 0 \
            or args.outage < 0 or args.recover_timeout < 0:
        err("soakcheck: durations must be positive")
        return 2
    if args.xrun_max < 0:
        err("soakcheck: --xrun-max must be >= 0")
        return 2
    if args.check_kernel_log and not args.check_log:
        err("soakcheck: --check-kernel-log needs --check-log")
        return 2
    if args.check_log:
        return check_log(args)
    if args.bin_dir:
        log(f"--bin-dir {args.bin_dir} ignored: soaking the installed units")
    if not args.out:
        args.out = "soak-" + time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
    try:
        return live_run(args)
    except KeyboardInterrupt:
        return 1


if __name__ == "__main__":
    sys.exit(main())
