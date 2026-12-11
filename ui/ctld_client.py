"""ctld's line protocol, from ui's side (src/ctl/ctldproto.h).

ui talks only to ctld's Unix socket and never maps shm (ARCHIVE.md/ProposedStructure.md
section 3). The parsers are pure and unit-tested. CtldConn holds the single
asyncio connection; ctld serves many request lines per connection."""

import asyncio
import math
import re

SOCKET = "/run/ctld/ctld.sock"   # ctld.service RuntimeDirectory=ctld
TIMEOUT_S = 1.0
LINE_MAX = 640                    # ctld's SOCK_LINE_MAX (src/ctl/sock.h)

ERR_NO_STATUS = 4                 # CTLD_ERR_NO_STATUS

NAME_RE = re.compile(r"^[A-Za-z0-9_-]{1,31}$")   # CTLD_NAME_MAX, ctldproto.h

# METERS fields in order (ctldproto.h). A 10th, bypass, is appended once
# ctld_proto_fmt_meters carries it (ShortPlan, Aaron's "Bypass in METERS").
METERS_FIELDS = ("peak_source", "peak_system", "peak_out", "gain_min", "xruns",
                 "heartbeat", "mute_state", "mute_reason", "window")
INT_FIELDS = ("xruns", "heartbeat", "mute_state", "mute_reason", "window", "bypass")

# src/common/mutegate.h
MUTE_STATES = {0: "muted", 1: "fading_in", 2: "live"}
MUTE_REASONS = ((1, "lock"), (2, "selfcheck"), (4, "params"))


class CtldError(Exception):
    """ctld replied ERR <code> <msg>."""

    def __init__(self, code, msg):
        super().__init__(f"ERR {code} {msg}")
        self.code = code
        self.msg = msg


def parse_err(line):
    """(code, msg) for an ERR line, else None."""
    toks = line.split(" ", 2)
    if len(toks) < 2 or toks[0] != "ERR":
        return None
    try:
        code = int(toks[1])
    except ValueError:
        return None
    return code, toks[2] if len(toks) == 3 else ""


def _check_err(line):
    e = parse_err(line)
    if e is not None:
        raise CtldError(*e)


def parse_meters(line):
    """METERS line -> dict. Raises CtldError for ERR, ValueError otherwise."""
    _check_err(line)
    toks = line.split()
    if not toks or toks[0] != "METERS":
        raise ValueError(f"not a METERS line: {line[:80]!r}")
    vals = toks[1:]
    names = METERS_FIELDS
    if len(vals) == len(METERS_FIELDS) + 1:
        names = METERS_FIELDS + ("bypass",)
    elif len(vals) != len(METERS_FIELDS):
        raise ValueError(f"METERS has {len(vals)} fields: {line[:80]!r}")
    m = {}
    for k, v in zip(names, vals):
        if k in INT_FIELDS:
            n = int(v)
            if n < 0:
                raise ValueError(f"METERS {k} negative: {v!r}")
            m[k] = n
        else:
            f = float(v)
            if not math.isfinite(f):
                raise ValueError(f"METERS {k} not finite: {v!r}")
            m[k] = f
    m["mute_name"] = MUTE_STATES.get(m["mute_state"], f"unknown({m['mute_state']})")
    m["mute_reasons"] = [n for bit, n in MUTE_REASONS if m["mute_reason"] & bit]
    return m


def parse_preset(line):
    """PRESET <name> BYPASS <0|1> CEILING <dbfs> -> dict."""
    _check_err(line)
    toks = line.split()
    if len(toks) != 6 or toks[0] != "PRESET" or toks[2] != "BYPASS" or \
            toks[4] != "CEILING" or not NAME_RE.match(toks[1]) or \
            toks[3] not in ("0", "1"):
        raise ValueError(f"not a PRESET line: {line[:80]!r}")
    ceiling = float(toks[5])
    if not math.isfinite(ceiling):
        raise ValueError(f"PRESET ceiling not finite: {line[:80]!r}")
    return {"name": toks[1], "bypass": int(toks[3]), "ceiling_dbfs": ceiling}


def parse_presets(line):
    """PRESETS <name> ... -> list of names."""
    _check_err(line)
    toks = line.split()
    if not toks or toks[0] != "PRESETS":
        raise ValueError(f"not a PRESETS line: {line[:80]!r}")
    for n in toks[1:]:
        if not NAME_RE.match(n):
            raise ValueError(f"bad preset name {n!r}")
    return toks[1:]


class CtldConn:
    """One connection to ctld, reopened on the next request after any failure.
    The lock serialises the meters poll and control requests, which share it."""

    def __init__(self, path=SOCKET, timeout=TIMEOUT_S):
        self.path = path
        self.timeout = timeout
        self.reader = None
        self.writer = None
        self.lock = asyncio.Lock()

    async def close(self):
        w, self.reader, self.writer = self.writer, None, None
        if w is not None:
            w.close()
            try:
                await w.wait_closed()
            except OSError:
                pass

    async def _request(self, line):
        if self.writer is None:
            self.reader, self.writer = await asyncio.open_unix_connection(
                self.path, limit=LINE_MAX)
        self.writer.write(line.encode("ascii") + b"\n")
        await self.writer.drain()
        reply = await self.reader.readline()
        if not reply.endswith(b"\n"):
            raise ConnectionError("ctld closed the connection")
        return reply.decode("ascii", "replace").rstrip("\r\n")

    async def request(self, line):
        """Sends one request line and returns ctld's reply line. Raises OSError
        (incl. ConnectionError) or asyncio.TimeoutError; the connection is
        closed first, so the next call reconnects."""
        if len(line) >= LINE_MAX or "\n" in line or "\r" in line:
            raise ValueError("bad request line")
        async with self.lock:
            try:
                return await asyncio.wait_for(self._request(line), self.timeout)
            except (OSError, asyncio.TimeoutError, ValueError, UnicodeError):
                await self.close()
                raise
