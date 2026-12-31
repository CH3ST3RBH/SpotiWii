"""Run with: python3 -m unittest discover tests"""
import base64
import hashlib
import json
import pathlib
import socket
import struct
import sys
import threading
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "helper"))
import spwiitify_helper as helper  # noqa: E402


def entity(name):
    return {"entity": {"decorations": {"identity": {"name": name}}}}


STATE = {
    "type": "playback_state", "status": "playing", "volume": 40,
    "position": {"position_ms": 1500, "timestamp_ms": 1, "speed": 1.0},
    "item": {"decorations": {
        "identity": {"name": "D\u00e9j\u00e0 Vu"},
        "creators": [entity("Beyonc\u00e9"), entity("Jay-Z")],
        "parent": entity("B\u2019Day"),
        "playback": {"duration_ms": 240000}}},
}


def take(sock, count):
    data = b""
    while len(data) < count:
        part = sock.recv(count - len(data))
        if not part:
            raise EOFError
        data += part
    return data


def next_message(sock, kind):
    while True:
        head = take(sock, 8)
        payload = take(sock, struct.unpack(">I", head[4:])[0])
        if head[:1] == kind:
            return payload


class FakeSoloist:
    """Speaks just enough WebSocket to stand in for Soloist."""

    def __init__(self):
        self.commands = []
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        sock, _ = self.server.accept()
        request = b""
        while b"\r\n\r\n" not in request:
            request += sock.recv(4096)
        key = request.split(b"Sec-WebSocket-Key: ")[1].split(b"\r\n")[0]
        accept = base64.b64encode(hashlib.sha1(
            key + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
        sock.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                     b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
        while True:
            head = take(sock, 2)
            mask = take(sock, 4)
            body = bytes(b ^ mask[i % 4]
                         for i, b in enumerate(take(sock, head[1] & 0x7F)))
            command = json.loads(body)
            self.commands.append(command)
            if command["command"] == "get_state":
                reply = json.dumps(STATE).encode()
                sock.sendall(b"\x89\x00\x81\x7e" + struct.pack(">H", len(reply)) + reply)
                take(sock, 6)  # the pong


class HelperTest(unittest.TestCase):
    def setUp(self):
        self.hub = helper.Hub()
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.addCleanup(self.listener.close)
        threading.Thread(target=helper.serve, args=(self.hub, self.listener),
                         daemon=True).start()

    def connect(self):
        sock = socket.create_connection(self.listener.getsockname(), timeout=5)
        self.addCleanup(sock.close)
        sock.sendall(b"SPW1")
        self.assertEqual(take(sock, 4), b"SPW1")
        return sock

    def test_sound_arrives_unchanged(self):
        wii = self.connect()
        next_message(wii, b"M")
        chunk = bytes(range(256)) * 15
        self.hub.sound(chunk)
        self.assertEqual(next_message(wii, b"A"), chunk)

    def test_keeps_talking_when_silent(self):
        wii = self.connect()
        self.assertEqual(next_message(wii, b"P"), b"")

    def test_new_wii_replaces_old(self):
        first = self.connect()
        next_message(first, b"M")
        second = self.connect()
        next_message(second, b"M")
        with self.assertRaises((EOFError, ConnectionError)):
            while True:
                next_message(first, b"A")

    def test_slow_wii_loses_old_sound_only(self):
        client = helper.Client(None, "")
        for number in range(100):
            client.push_sound(number)
        self.assertEqual(list(client.sound), list(range(75, 100)))

    def test_only_local_addresses(self):
        self.assertTrue(helper.is_local("192.168.1.20"))
        self.assertFalse(helper.is_local("8.8.8.8"))

    def test_soloist_details_and_buttons(self):
        soloist = FakeSoloist()
        bridge = helper.Soloist(self.hub, "127.0.0.1", soloist.port)
        threading.Thread(target=bridge.run, daemon=True).start()
        deadline = time.time() + 5
        while bridge.status != "playing" and time.time() < deadline:
            time.sleep(0.01)
        wii = self.connect()
        self.assertEqual(
            next_message(wii, b"M"),
            b"Deja Vu\nBeyonce, Jay-Z\nB'Day\nplaying\n1500\n240000\n40")
        wii.sendall(b"pn+?")
        while len(soloist.commands) < 4 and time.time() < deadline:
            time.sleep(0.01)
        self.assertEqual(
            [(c["command"], c.get("volume")) for c in soloist.commands],
            [("get_state", None), ("pause", None), ("skip_next", None), ("set_volume", 45)])


if __name__ == "__main__":
    unittest.main()
