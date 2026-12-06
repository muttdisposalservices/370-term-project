import asyncio
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import ws  # noqa: E402

MASK = b"\x37\xfa\x21\x3d"


def client_frame(opcode, payload, fin=True, masked=True, rsv=0):
    """A frame as a browser sends it (masked), for read_frame."""
    n = len(payload)
    head = bytes([(0x80 if fin else 0) | rsv | opcode])
    mbit = 0x80 if masked else 0
    if n < 126:
        head += bytes([mbit | n])
    elif n < 0x10000:
        head += bytes([mbit | 126]) + struct.pack("!H", n)
    else:
        head += bytes([mbit | 127]) + struct.pack("!Q", n)
    if not masked:
        return head + payload
    return head + MASK + bytes(c ^ MASK[i & 3] for i, c in enumerate(payload))


def read(data, max_len=ws.MAX_LEN):
    async def go():
        r = asyncio.StreamReader()
        r.feed_data(data)
        r.feed_eof()
        return await ws.read_frame(r, max_len)
    return asyncio.run(go())


def decode_server(frame):
    """(fin, opcode, payload) of an unmasked server frame."""
    fin, opcode = frame[0] & 0x80, frame[0] & 0x0F
    assert not frame[1] & 0x80, "server frame masked"
    n, off = frame[1] & 0x7F, 2
    if n == 126:
        (n,), off = struct.unpack("!H", frame[2:4]), 4
    elif n == 127:
        (n,), off = struct.unpack("!Q", frame[2:10]), 10
    payload = frame[off:]
    assert len(payload) == n
    return bool(fin), opcode, payload


class TestHandshake(unittest.TestCase):
    def test_rfc_example(self):
        # RFC 6455 section 1.3
        self.assertEqual(ws.accept_key("dGhlIHNhbXBsZSBub25jZQ=="),
                         "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")

    def test_valid_key(self):
        self.assertTrue(ws.valid_key("dGhlIHNhbXBsZSBub25jZQ=="))
        self.assertFalse(ws.valid_key("c2hvcnQ="))          # 5 bytes
        self.assertFalse(ws.valid_key("not base64!!"))
        self.assertFalse(ws.valid_key(""))


class TestFrames(unittest.TestCase):
    def test_server_lengths(self):
        for n in (0, 125, 126, 65535, 65536):
            p = bytes(i & 0xFF for i in range(n))
            fin, op, got = decode_server(ws.encode_frame(ws.OP_TEXT, p))
            self.assertTrue(fin)
            self.assertEqual(op, ws.OP_TEXT)
            self.assertEqual(got, p, msg=n)

    def test_client_round_trip(self):
        for n in (0, 125, 126, 65536):
            p = bytes((i * 7) & 0xFF for i in range(n))
            op, got = read(client_frame(ws.OP_TEXT, p), max_len=1 << 20)
            self.assertEqual((op, got), (ws.OP_TEXT, p), msg=n)

    def test_control_frames(self):
        self.assertEqual(read(client_frame(ws.OP_PING, b"hi")), (ws.OP_PING, b"hi"))
        close = struct.pack("!H", 1000)
        self.assertEqual(read(client_frame(ws.OP_CLOSE, close)), (ws.OP_CLOSE, close))

    def test_close_frame(self):
        fin, op, p = decode_server(ws.close_frame(1009, "too big"))
        self.assertEqual(op, ws.OP_CLOSE)
        self.assertEqual(p, struct.pack("!H", 1009) + b"too big")

    def assert_closes(self, data, code, max_len=ws.MAX_LEN):
        with self.assertRaises(ws.WsClose) as cm:
            read(data, max_len)
        self.assertEqual(cm.exception.code, code)

    def test_unmasked_rejected(self):
        self.assert_closes(client_frame(ws.OP_TEXT, b"x", masked=False), ws.CLOSE_PROTOCOL)

    def test_fragmented_rejected(self):
        self.assert_closes(client_frame(ws.OP_TEXT, b"x", fin=False), ws.CLOSE_UNSUPPORTED)
        self.assert_closes(client_frame(ws.OP_CONT, b"x"), ws.CLOSE_UNSUPPORTED)

    def test_too_big_rejected(self):
        self.assert_closes(client_frame(ws.OP_TEXT, b"x" * 1025), ws.CLOSE_TOO_BIG)
        self.assert_closes(client_frame(ws.OP_TEXT, b"x" * 70000), ws.CLOSE_TOO_BIG)

    def test_bad_control_and_rsv(self):
        self.assert_closes(client_frame(ws.OP_PING, b"x" * 126), ws.CLOSE_PROTOCOL)
        self.assert_closes(client_frame(ws.OP_PING, b"x", fin=False), ws.CLOSE_PROTOCOL)
        self.assert_closes(client_frame(ws.OP_TEXT, b"x", rsv=0x40), ws.CLOSE_PROTOCOL)
        self.assert_closes(client_frame(0x3, b"x"), ws.CLOSE_PROTOCOL)

    def test_eof_mid_frame(self):
        with self.assertRaises(asyncio.IncompleteReadError):
            read(client_frame(ws.OP_TEXT, b"hello")[:4])


if __name__ == "__main__":
    unittest.main()
