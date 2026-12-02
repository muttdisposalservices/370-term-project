#!/usr/bin/env python3
"""Dump a storelog file (src/common/storelog.h) for demos and debugging.

Ungraded helper: it only reads. Recovery is done by the daemon's C code on
open; this tool reports what that recovery *would* do with the tail, using
the same rules, so a torn-tail or corruption demo can be shown before and
after a restart.

    tools/storelog_dump.py /var/lib/dspunit/levels.dlog
    tools/storelog_dump.py --hex 32 --last 10 levels.dlog
"""
import argparse
import os
import struct
import sys
import zlib

MAGIC = 0x474C5344
HDR = 16
MAX_PAYLOAD = 1024
MAX_REC = HDR + MAX_PAYLOAD + 4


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


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("path")
    ap.add_argument("--hex", type=int, default=16, metavar="N",
                    help="payload bytes to show per record (default 16)")
    ap.add_argument("--last", type=int, default=0, metavar="N",
                    help="show only the last N records")
    args = ap.parse_args()

    try:
        with open(args.path, "rb") as f:
            data = f.read()
    except OSError as e:
        print(f"{args.path}: {e.strerror}", file=sys.stderr)
        return 1

    it = records(data)
    rows, bad = [], len(data)
    while True:
        try:
            rows.append(next(it))
        except StopIteration as stop:
            bad = stop.value if stop.value is not None else len(data)
            break

    shown = rows[-args.last:] if args.last > 0 else rows
    for off, seq, payload in shown:
        print(f"seq {seq:>10}  off {off:>10}  len {len(payload):>4}  "
              f"{payload[:args.hex].hex(' ')}")

    tail = len(data) - bad
    print(f"-- {len(rows)} valid records, {os.path.getsize(args.path)} bytes")
    if tail == 0:
        print("-- clean: ends on a record boundary")
    elif tail <= MAX_REC:
        print(f"-- torn tail: {tail} bytes at offset {bad}; open will truncate them")
    else:
        nxt = rows[-1][1] + 1 if rows else 0
        print(f"-- corrupt at offset {bad} with {tail} bytes after it; open will "
              f"quarantine the file as <name>.corrupt-{nxt}-<n>")
    return 0


if __name__ == "__main__":
    sys.exit(main())
