#!/usr/bin/env python3
"""Dump a storelog file (src/common/storelog.h) for demos and debugging.

Ungraded helper: it only reads. Recovery is done by the daemon's C code on
open; this tool reports what that recovery *would* do with the tail, using
the same rules, so a torn-tail or corruption demo can be shown before and
after a restart.

    tools/storelog_dump.py /var/lib/dspunit/levels.dlog
    tools/storelog_dump.py --hex 32 --last 10 levels.dlog
    tools/storelog_dump.py --follow --last 5 levels.dlog   (live, Ctrl-C stops)

analyzerd's summary records (payload v1, analysis/summary.h) are decoded:
hops read/valid, levels in dBFS, delay, coherence, drops and resets.
--raw shows them as hex instead.
"""
import argparse
import math
import os
import struct
import sys
import time
import zlib

MAGIC = 0x474C5344
HDR = 16
MAX_PAYLOAD = 1024
MAX_REC = HDR + MAX_PAYLOAD + 4

# analyzerd's payload v1 (analysis/summary.h).
SUMMARY_V1 = struct.Struct("<HHHHQQffffffQI")
assert SUMMARY_V1.size == 60


def db(x):
    """Linear full-scale level to dBFS, for display only."""
    return "  -inf" if x <= 0 else f"{20 * math.log10(x):6.1f}"


def summary(payload):
    """One line for an analyzerd summary record, or None if it isn't v1."""
    if len(payload) != SUMMARY_V1.size:
        return None
    (ver, hops, valid, resets, _rt, mono, src_rms, src_pk, sys_rms, sys_pk,
     delay, coh, dropped, frames) = SUMMARY_V1.unpack(payload)
    if ver != 1:
        return None
    est = "no estimate" if math.isnan(delay) else \
        f"delay {delay:7.2f} ms  coh {coh:4.2f}"
    return (f"t {mono / 1e9:10.1f}s  hops {hops:>2}/{valid:<2}  "
            f"src {db(src_rms)} rms {db(src_pk)} pk  "
            f"sys {db(sys_rms)} rms {db(sys_pk)} pk  {est}  "
            f"drop {dropped}  resets {resets}  frames {frames}")


def records(data):
    """Yields (offset, seq, payload) for the valid prefix, then stops.
    Returns the offset of the first invalid byte via StopIteration.value."""
    off, prev = 0, None
    while off < len(data):
        if len(data) - off < HDR:
            return off
        magic, n, seq = struct.unpack_from("<IIQ", data, off)
        if magic != MAGIC or not 0 < n <= MAX_PAYLOAD:
            return off
        end = off + HDR + n + 4
        if end > len(data):
            return off
        (crc,) = struct.unpack_from("<I", data, off + HDR + n)
        if zlib.crc32(data[off:off + HDR + n]) != crc:
            return off
        if prev is not None and seq != prev + 1:
            return off
        yield off, seq, data[off + HDR:off + HDR + n]
        prev, off = seq, end
    return off


def parse(data):
    """(rows, offset of the first invalid byte) for the valid prefix of data."""
    it = records(data)
    rows = []
    while True:
        try:
            rows.append(next(it))
        except StopIteration as stop:
            return rows, stop.value if stop.value is not None else len(data)


def line(off, seq, payload, args):
    out = None if args.raw else summary(payload)
    if out is None:
        out = f"len {len(payload):>4}  {payload[:args.hex].hex(' ')}"
    return f"seq {seq:>10}  off {off:>10}  {out}"


def follow(path, pos, prev, ino, args):
    """Prints each record appended after offset pos until Ctrl-C.

    A partly written record at the end is normal here: it is left until it
    completes. A file that shrinks below pos (a torn tail truncated by
    analyzerd's recovery) is rescanned without reprinting; a replaced file
    (quarantined, recreated) is printed from the start."""
    print("-- following; Ctrl-C stops", flush=True)
    corrupt_at = None
    missing = False
    while True:
        time.sleep(0.5)
        try:
            st = os.stat(path)
            with open(path, "rb") as f:
                if st.st_ino != ino:
                    print(f"-- file replaced (quarantined or recreated): reading "
                          f"the new file from the start", flush=True)
                    ino, pos, prev, corrupt_at = st.st_ino, 0, None, None
                elif st.st_size < pos:
                    rows, bad = parse(f.read())
                    pos = bad
                    prev = rows[-1][1] if rows else None
                    corrupt_at = None
                    print(f"-- file shrank to {st.st_size} bytes: {len(rows)} valid "
                          f"records, resuming after seq {prev}", flush=True)
                    continue
                f.seek(pos)
                data = f.read()
        except FileNotFoundError:
            if not missing:
                print(f"-- {path} is gone; waiting for it", flush=True)
            missing = True
            continue
        except OSError as e:
            print(f"{path}: {e.strerror}", file=sys.stderr)
            return 1
        missing = False

        rows, bad = parse(data)
        for off, seq, payload in rows:
            if prev is not None and seq != prev + 1:
                print(f"-- seq gap: {prev} -> {seq}", flush=True)
            print(line(pos + off, seq, payload, args), flush=True)
            prev = seq
        pos += bad
        if len(data) - bad > MAX_REC and corrupt_at != pos:
            corrupt_at = pos
            print(f"-- corrupt at offset {pos}: waiting (a restart of the writer "
                  f"quarantines the file)", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("path")
    ap.add_argument("--hex", type=int, default=16, metavar="N",
                    help="payload bytes to show per record (default 16)")
    ap.add_argument("--last", type=int, default=0, metavar="N",
                    help="show only the last N records")
    ap.add_argument("--raw", action="store_true",
                    help="hex even for analyzerd summary (v1) payloads")
    ap.add_argument("--follow", action="store_true",
                    help="then print each new record as it is appended")
    args = ap.parse_args()

    try:
        with open(args.path, "rb") as f:
            ino = os.fstat(f.fileno()).st_ino
            data = f.read()
    except OSError as e:
        print(f"{args.path}: {e.strerror}", file=sys.stderr)
        return 1

    rows, bad = parse(data)
    shown = rows[-args.last:] if args.last > 0 else rows
    for off, seq, payload in shown:
        print(line(off, seq, payload, args))

    tail = len(data) - bad
    print(f"-- {len(rows)} valid records, {len(data)} bytes")
    if tail == 0:
        print("-- clean: ends on a record boundary")
    elif tail <= MAX_REC:
        print(f"-- torn tail: {tail} bytes at offset {bad}; open will truncate them")
    else:
        nxt = rows[-1][1] + 1 if rows else 0
        print(f"-- corrupt at offset {bad} with {tail} bytes after it; open will "
              f"quarantine the file as <name>.corrupt-{nxt}-<n>")
    if not args.follow:
        return 0
    try:
        return follow(args.path, bad, rows[-1][1] if rows else None, ino, args)
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    sys.exit(main())
