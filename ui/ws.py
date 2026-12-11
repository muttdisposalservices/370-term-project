"""A minimal RFC 6455 WebSocket, server side only, on asyncio streams.

Stdlib only: the Pi has no websocket package, and apt is out once the
firewall is up (ARCHIVE.md/ProposedStructure.md section 2). ui needs only small text
frames. So, by design:
  - no fragmentation (FIN=0 or a continuation frame closes with 1003);
  - no extensions or subprotocols;
  - client frames must be masked (RFC 6455 5.1; otherwise close 1002);
  - payloads over max_len close with 1009.
Server frames are never masked."""

import base64
import hashlib
import struct

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

OP_CONT = 0x0
OP_TEXT = 0x1
OP_BINARY = 0x2
OP_CLOSE = 0x8
OP_PING = 0x9
OP_PONG = 0xA

CLOSE_NORMAL = 1000
CLOSE_PROTOCOL = 1002
CLOSE_UNSUPPORTED = 1003
CLOSE_TOO_BIG = 1009

MAX_LEN = 1024


class WsClose(Exception):
    """The connection must close with this code (sent by the caller)."""

    def __init__(self, code, reason=""):
        super().__init__(f"{code} {reason}")
        self.code = code
        self.reason = reason


def accept_key(key):
    """Sec-WebSocket-Accept for a client's Sec-WebSocket-Key."""
    digest = hashlib.sha1((key + GUID).encode("ascii")).digest()
    return base64.b64encode(digest).decode("ascii")


def valid_key(key):
    """A Sec-WebSocket-Key must be base64 of 16 bytes (RFC 6455 4.1)."""
    try:
        return len(base64.b64decode(key, validate=True)) == 16
    except (ValueError, TypeError):
        return False


def encode_frame(opcode, payload):
    """One unmasked, unfragmented frame."""
    n = len(payload)
    head = bytes([0x80 | opcode])
    if n < 126:
        head += bytes([n])
    elif n < 0x10000:
        head += bytes([126]) + struct.pack("!H", n)
    else:
        head += bytes([127]) + struct.pack("!Q", n)
    return head + payload


def close_frame(code, reason=""):
    return encode_frame(OP_CLOSE, struct.pack("!H", code) + reason.encode("utf-8")[:120])


async def read_frame(reader, max_len=MAX_LEN):
    """(opcode, payload) of the next frame. Raises WsClose for a protocol
    violation, asyncio.IncompleteReadError at EOF."""
    b0, b1 = await reader.readexactly(2)
    fin, rsv, opcode = b0 & 0x80, b0 & 0x70, b0 & 0x0F
    masked, n = b1 & 0x80, b1 & 0x7F
    if rsv:
        raise WsClose(CLOSE_PROTOCOL, "reserved bits set")
    if not masked:
        raise WsClose(CLOSE_PROTOCOL, "client frame not masked")
    if opcode in (OP_CLOSE, OP_PING, OP_PONG):
        if not fin or n > 125:
            raise WsClose(CLOSE_PROTOCOL, "bad control frame")
    elif opcode in (OP_TEXT, OP_BINARY):
        if not fin:
            raise WsClose(CLOSE_UNSUPPORTED, "fragmented frames not supported")
    elif opcode == OP_CONT:
        raise WsClose(CLOSE_UNSUPPORTED, "fragmented frames not supported")
    else:
        raise WsClose(CLOSE_PROTOCOL, "unknown opcode")
    if n == 126:
        (n,) = struct.unpack("!H", await reader.readexactly(2))
    elif n == 127:
        (n,) = struct.unpack("!Q", await reader.readexactly(8))
    if n > max_len:
        raise WsClose(CLOSE_TOO_BIG, "frame too big")
    mask = await reader.readexactly(4)
    data = await reader.readexactly(n)
    payload = bytes(c ^ mask[i & 3] for i, c in enumerate(data))
    return opcode, payload
