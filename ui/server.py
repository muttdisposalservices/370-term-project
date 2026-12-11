#!/usr/bin/env python3
"""ui: the LAN web interface (ARCHIVE.md/ProposedStructure.md section 3).

It talks only to ctld's Unix socket and never maps shm. Meters, mute state
and audiod's liveness are pushed to the browser over a WebSocket at 20 Hz.
Control requests (bypass, preset, ceiling) are forwarded to ctld as they
are, and ctld does the real validation. No graded mechanism lives here
(CLAUDE.md): ui only displays and forwards.

audiod's liveness comes from the METERS heartbeat (liveness.py). The shm
segments outlive audiod, so a reply that parses fine proves nothing.

Supervisable like the C daemons (CLAUDE.md):
  - READY=1 once listening, then WATCHDOG=1 every 5 s from the poll loop,
    so a wedged loop stops it (for a unit with Type=notify, WatchdogSec=10);
  - the soak heartbeat line ("heartbeat uptime=<s>s rss_kb=<n> fds=<n> ...",
    src/common/procstat.h) 30 s after start, then every 10 min.

Exit codes:
  0  SIGTERM/SIGINT, clean stop
  1  internal error (the poll loop died)
  2  bad arguments, or the page (static/index.html) can't be read
  3  can't listen on --host/--port"""

import argparse
import asyncio
import json
import math
import os
import signal
import socket
import sys
import time
from collections import deque

import liveness
import ws
from ctld_client import (ERR_NO_STATUS, NAME_RE, SOCKET, CtldConn, CtldError,
                         parse_meters, parse_preset, parse_presets)

EXIT_OK, EXIT_INTERNAL, EXIT_USAGE, EXIT_LISTEN = 0, 1, 2, 3

PORT = 8080
POLL_S = 0.05            # 20 Hz, ARCHIVE.md/ProposedStructure.md data-flow rates
PRESET_EVERY_S = 1.0
WD_S = 5.0               # WATCHDOG=1, for WatchdogSec=10
HB_FIRST_S = 30.0        # procstat.h HEARTBEAT_FIRST_NS
HB_EVERY_S = 600.0       # procstat.h HEARTBEAT_EVERY_NS
LIMIT_S = 10.0           # rate-limited log lines
MAX_CLIENTS = 8          # WebSocket clients, as ctld's SOCK_MAX_CLIENTS
HEAD_MAX = 8192          # HTTP request head
HEAD_TIMEOUT_S = 5.0
SEND_TIMEOUT_S = 5.0     # a browser that can't take a frame for this long is dropped
CTL_QUEUE_MAX = 16       # replies queued per client
DB_FLOOR = -120.0

STATIC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "static", "index.html")

SD_ERR, SD_WARNING, SD_INFO = "<3>", "<4>", "<6>"


def log(lvl, msg):
    print(f"{lvl}ui: {msg}", file=sys.stderr, flush=True)


def sd_notify(state):
    """sd_notify(3) without libsystemd: one datagram to $NOTIFY_SOCKET."""
    path = os.environ.get("NOTIFY_SOCKET")
    if not path:
        return
    if path[0] == "@":
        path = "\0" + path[1:]
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
            s.connect(path)
            s.sendall(state.encode("utf-8"))
    except OSError as e:
        log(SD_ERR, f"sd_notify: {e}")


def procstat():
    """'rss_kb=<n> fds=<n>' as procstat_fmt writes it ('unknown' on error)."""
    rss = fds = "unknown"
    try:
        with open("/proc/self/statm") as f:
            rss = str(int(f.read().split()[1]) * os.sysconf("SC_PAGE_SIZE") // 1024)
    except (OSError, ValueError, IndexError) as e:
        log(SD_ERR, f"heartbeat: /proc/self/statm: {e}")
    try:
        fds = str(len(os.listdir("/proc/self/fd")) - 1)   # not the one listing it
    except OSError as e:
        log(SD_ERR, f"heartbeat: /proc/self/fd: {e}")
    return f"rss_kb={rss} fds={fds}"


def db(x):
    if x <= 0.0:
        return DB_FLOOR
    return max(DB_FLOOR, 20.0 * math.log10(x))


class Client:
    """One WebSocket. Only the newest snapshot is kept, so a slow browser
    never stalls the poll loop. Control replies and close frames are queued
    and never dropped in favour of a snapshot."""

    def __init__(self, writer, peer):
        self.writer = writer
        self.peer = peer
        self.snap = None
        self.ctl = deque()
        self.wake = asyncio.Event()
        self.closing = False

    def push_snapshot(self, frame):
        self.snap = frame
        self.wake.set()

    def push_ctl(self, frame):
        if len(self.ctl) < CTL_QUEUE_MAX:
            self.ctl.append(frame)
            self.wake.set()

    def finish(self):
        self.closing = True
        self.wake.set()

    async def send_loop(self):
        try:
            while True:
                await self.wake.wait()
                self.wake.clear()
                while self.ctl:
                    self.writer.write(self.ctl.popleft())
                if self.snap is not None and not self.closing:
                    self.writer.write(self.snap)
                    self.snap = None
                await asyncio.wait_for(self.writer.drain(), SEND_TIMEOUT_S)
                if self.closing:
                    return
        except (OSError, asyncio.TimeoutError):
            pass
        finally:
            self.writer.close()


class Ui:
    def __init__(self, args, page):
        self.args = args
        self.page = page
        self.ctld = None          # made inside the loop (asyncio.Lock, 3.9)
        self.live = liveness.Liveness()
        self.clients = set()
        self.stop = None
        self.exit_code = EXIT_OK
        self.ctld_up = None       # None until the first attempt
        self.meters = None
        self.preset = None
        self.presets = []
        self.next_preset = 0.0
        self.polls = 0
        self.start = time.monotonic()
        self.limits = {}

    def limit(self, key, now):
        if now < self.limits.get(key, 0.0):
            return False
        self.limits[key] = now + LIMIT_S
        return True

    # ---- ctld ---------------------------------------------------------

    def set_ctld(self, up, why=""):
        if up and self.ctld_up is not True:
            log(SD_INFO, f"ctld reachable at {self.args.socket}")
        elif not up and self.ctld_up is not False:
            log(SD_WARNING, f"ctld unreachable at {self.args.socket}: {why}")
        self.ctld_up = up

    async def poll_meters(self):
        try:
            line = await self.ctld.request("GET_METERS")
            m = parse_meters(line)
        except CtldError as e:
            self.set_ctld(True)
            self.meters = None
            if e.code == ERR_NO_STATUS:
                if self.live.state != liveness.NO_STATUS:
                    log(SD_INFO, "ctld has no status block: waiting for audiod")
                self.live.no_status()
            elif self.limit("meters", time.monotonic()):
                log(SD_ERR, f"GET_METERS: {e}")
            return
        except (OSError, asyncio.TimeoutError) as e:
            self.set_ctld(False, str(e) or type(e).__name__)
            self.meters = None
            self.live.ctld_down()
            return
        except ValueError as e:
            self.set_ctld(True)
            if self.limit("meters", time.monotonic()):
                log(SD_ERR, f"GET_METERS: {e}")
            return
        self.set_ctld(True)
        self.polls += 1
        old = self.live.last_hb
        events, age = self.live.update(m["heartbeat"], time.monotonic())
        if liveness.EV_DOWN in events:
            log(SD_WARNING, f"audiod down: status heartbeat {m['heartbeat']} unchanged "
                f"for {age * 1000:.0f} ms")
        if liveness.EV_RESTARTED in events:
            log(SD_INFO, f"audiod restarted: heartbeat {old} -> {m['heartbeat']}")
        if liveness.EV_BACK in events:
            log(SD_INFO, f"audiod back after {age * 1000:.0f} ms")
        self.meters = m

    async def poll_presets(self):
        try:
            self.preset = parse_preset(await self.ctld.request("GET_PRESET"))
            self.presets = parse_presets(await self.ctld.request("LIST_PRESETS"))
        except (CtldError, OSError, asyncio.TimeoutError, ValueError) as e:
            # poll_meters reports the connection itself
            if self.ctld_up and self.limit("presets", time.monotonic()):
                log(SD_ERR, f"presets: {e}")

    def snapshot(self):
        m = self.meters
        meters = None
        if m is not None:
            meters = {
                "source_db": db(m["peak_source"]),
                "system_db": db(m["peak_system"]),
                "out_db": db(m["peak_out"]),
                "gr_db": -db(m["gain_min"]),
                "xruns": m["xruns"],
                "window": m["window"],
                "mute": m["mute_name"],
                "mute_reasons": m["mute_reasons"],
                "bypass": m.get("bypass"),
            }
        return {"type": "state", "audiod": self.live.state,
                "ctld": "up" if self.ctld_up else "down",
                "meters": meters, "preset": self.preset, "presets": self.presets}

    def broadcast(self, obj):
        frame = ws.encode_frame(ws.OP_TEXT, json.dumps(obj).encode("utf-8"))
        for c in self.clients:
            c.push_snapshot(frame)

    async def poll_loop(self):
        now = time.monotonic()
        next_tick, next_wd, next_hb = now, now, self.start + HB_FIRST_S
        while not self.stop.is_set():
            await self.poll_meters()
            now = time.monotonic()
            if self.ctld_up and now >= self.next_preset:
                await self.poll_presets()
                self.next_preset = now + PRESET_EVERY_S
            self.broadcast(self.snapshot())
            if now >= next_wd:
                sd_notify(f"WATCHDOG=1\nSTATUS=audiod {self.live.state}, "
                          f"ctld {'up' if self.ctld_up else 'down'}, "
                          f"{len(self.clients)} clients")
                next_wd = now + WD_S
            if now >= next_hb:
                log(SD_INFO, f"heartbeat uptime={int(now - self.start)}s {procstat()} "
                    f"clients={len(self.clients)} polls={self.polls}")
                next_hb = now + HB_EVERY_S
            next_tick += POLL_S
            delay = next_tick - time.monotonic()
            if delay < 0:           # fell behind: no burst of catch-up polls
                next_tick = time.monotonic()
                delay = 0
            try:
                await asyncio.wait_for(self.stop.wait(), delay)
            except asyncio.TimeoutError:
                pass

    # ---- control --------------------------------------------------------

    async def control(self, payload, peer):
        """One client JSON command -> the reply object. ui checks the shape
        only; the values are ctld's to judge."""
        try:
            msg = json.loads(payload.decode("utf-8"))
        except (UnicodeDecodeError, ValueError):
            return {"type": "reply", "ok": False, "error": "bad json"}
        if not isinstance(msg, dict):
            return {"type": "reply", "ok": False, "error": "bad command"}
        cmd = msg.get("cmd")
        if cmd == "set_bypass":
            v = msg.get("value")
            if v not in (0, 1) or isinstance(v, float):
                return {"type": "reply", "ok": False, "error": "bypass must be 0 or 1"}
            line = f"SET_BYPASS {int(v)}"
        elif cmd == "set_preset":
            v = msg.get("name")
            if not isinstance(v, str) or not NAME_RE.match(v):
                return {"type": "reply", "ok": False, "error": "bad preset name"}
            line = f"SET_PRESET {v}"
        elif cmd == "set_ceiling":
            v = msg.get("dbfs")
            if isinstance(v, bool) or not isinstance(v, (int, float)) or \
                    not math.isfinite(v):
                return {"type": "reply", "ok": False, "error": "ceiling must be a number"}
            line = f"SET_CEILING {float(v)!r}"
        else:
            return {"type": "reply", "ok": False, "error": "unknown command"}

        try:
            reply = await self.ctld.request(line)
        except (OSError, asyncio.TimeoutError, ValueError) as e:
            log(SD_WARNING, f"{line} from {peer}: ctld unreachable: {e}")
            return {"type": "reply", "ok": False, "cmd": cmd, "error": "ctld unreachable"}
        log(SD_INFO, f"{line} from {peer}: {reply}")
        if reply == "OK":
            self.next_preset = 0.0      # show the new preset on the next poll
            return {"type": "reply", "ok": True, "cmd": cmd}
        return {"type": "reply", "ok": False, "cmd": cmd, "error": reply}

    # ---- HTTP / WebSocket -------------------------------------------------

    @staticmethod
    def respond(writer, status, body=b"", ctype="text/plain; charset=utf-8"):
        writer.write((f"HTTP/1.1 {status}\r\nContent-Type: {ctype}\r\n"
                      f"Content-Length: {len(body)}\r\nCache-Control: no-store\r\n"
                      "Connection: close\r\n\r\n").encode("latin-1") + body)

    async def handle_conn(self, reader, writer):
        peer = writer.get_extra_info("peername")
        peer = f"{peer[0]}:{peer[1]}" if isinstance(peer, tuple) else str(peer)
        try:
            try:
                head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), HEAD_TIMEOUT_S)
            except asyncio.LimitOverrunError:
                self.respond(writer, "431 Request Header Fields Too Large")
                await writer.drain()
                return
            lines = head.decode("latin-1").split("\r\n")
            parts = lines[0].split(" ")
            if len(parts) != 3 or not parts[2].startswith("HTTP/1."):
                self.respond(writer, "400 Bad Request")
                await writer.drain()
                return
            method, path = parts[0], parts[1]
            hdr = {}
            for h in lines[1:]:
                k, sep, v = h.partition(":")
                if sep:
                    hdr[k.strip().lower()] = v.strip()
            if method != "GET":
                self.respond(writer, "405 Method Not Allowed")
            elif path in ("/", "/index.html"):
                self.respond(writer, "200 OK", self.page, "text/html; charset=utf-8")
            elif path == "/ws":
                await self.websocket(reader, writer, hdr, peer)
                return
            else:
                self.respond(writer, "404 Not Found")
            await writer.drain()
        except (asyncio.IncompleteReadError, asyncio.TimeoutError, OSError):
            pass
        finally:
            writer.close()

    async def websocket(self, reader, writer, hdr, peer):
        key = hdr.get("sec-websocket-key", "")
        conn = [t.strip().lower() for t in hdr.get("connection", "").split(",")]
        if hdr.get("upgrade", "").lower() != "websocket" or "upgrade" not in conn or \
                hdr.get("sec-websocket-version") != "13" or not ws.valid_key(key):
            self.respond(writer, "400 Bad Request")
            await writer.drain()
            return
        # Another site open in a LAN browser must not drive the controls.
        origin = hdr.get("origin")
        if origin is not None and origin.split("://", 1)[-1] != hdr.get("host"):
            self.respond(writer, "403 Forbidden")
            await writer.drain()
            return
        if len(self.clients) >= MAX_CLIENTS:
            self.respond(writer, "503 Service Unavailable")
            await writer.drain()
            return
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                      "Connection: Upgrade\r\n"
                      f"Sec-WebSocket-Accept: {ws.accept_key(key)}\r\n\r\n").encode("latin-1"))

        c = Client(writer, peer)
        self.clients.add(c)
        log(SD_INFO, f"client {peer} connected ({len(self.clients)} now)")
        sender = asyncio.ensure_future(c.send_loop())
        c.push_snapshot(ws.encode_frame(ws.OP_TEXT,
                                        json.dumps(self.snapshot()).encode("utf-8")))
        try:
            while not c.closing:
                op, payload = await ws.read_frame(reader)
                if op == ws.OP_CLOSE:
                    c.push_ctl(ws.close_frame(ws.CLOSE_NORMAL))
                    break
                if op == ws.OP_PING:
                    c.push_ctl(ws.encode_frame(ws.OP_PONG, payload))
                elif op == ws.OP_BINARY:
                    raise ws.WsClose(ws.CLOSE_UNSUPPORTED, "binary frames not supported")
                elif op == ws.OP_TEXT:
                    reply = await self.control(payload, peer)
                    c.push_ctl(ws.encode_frame(ws.OP_TEXT, json.dumps(reply).encode("utf-8")))
        except ws.WsClose as e:
            c.push_ctl(ws.close_frame(e.code, e.reason))
        except (asyncio.IncompleteReadError, OSError):
            pass
        finally:
            self.clients.discard(c)
            c.finish()
            try:
                await asyncio.wait_for(sender, SEND_TIMEOUT_S + 1)
            except asyncio.TimeoutError:
                pass
            log(SD_INFO, f"client {peer} gone ({len(self.clients)} now)")

    # ---- lifecycle ----------------------------------------------------------

    def poll_done(self, task):
        if task.cancelled():
            return
        e = task.exception()
        if e is not None:
            log(SD_ERR, f"poll loop died: {e!r}")
            self.exit_code = EXIT_INTERNAL
            self.stop.set()

    async def run(self):
        loop = asyncio.get_running_loop()
        self.stop = asyncio.Event()
        for sig in (signal.SIGTERM, signal.SIGINT):
            loop.add_signal_handler(sig, self.stop.set)
        self.ctld = CtldConn(self.args.socket)
        try:
            server = await asyncio.start_server(self.handle_conn, self.args.host,
                                                self.args.port, limit=HEAD_MAX,
                                                reuse_address=True)
        except OSError as e:
            log(SD_ERR, f"listen {self.args.host}:{self.args.port}: {e}")
            return EXIT_LISTEN
        log(SD_INFO, f"listening on {self.args.host}:{self.args.port}, "
            f"ctld at {self.args.socket}")
        sd_notify("READY=1")
        poll = asyncio.ensure_future(self.poll_loop())
        poll.add_done_callback(self.poll_done)

        await self.stop.wait()
        if self.exit_code == EXIT_OK:
            log(SD_INFO, "stopping")
        sd_notify("STOPPING=1")
        server.close()
        for c in list(self.clients):
            c.push_ctl(ws.close_frame(1001, "ui stopping"))
            c.finish()
        poll.cancel()
        try:
            await poll
        except asyncio.CancelledError:
            pass
        except Exception:       # already logged by poll_done
            pass
        await server.wait_closed()
        await self.ctld.close()
        return self.exit_code


def main(argv=None):
    p = argparse.ArgumentParser(description="dspunit LAN web ui")
    p.add_argument("--socket", default=SOCKET, help=f"ctld's socket (default {SOCKET})")
    p.add_argument("--host", default="0.0.0.0", help="listen address (default 0.0.0.0)")
    p.add_argument("--port", type=int, default=PORT, help=f"listen port (default {PORT})")
    args = p.parse_args(argv)        # exits 2 on bad arguments
    if not 1 <= args.port <= 65535:
        p.error("--port must be 1-65535")
    try:
        with open(STATIC, "rb") as f:
            page = f.read()
    except OSError as e:
        log(SD_ERR, f"{STATIC}: {e}")
        return EXIT_USAGE
    return asyncio.run(Ui(args, page).run())


if __name__ == "__main__":
    sys.exit(main())
