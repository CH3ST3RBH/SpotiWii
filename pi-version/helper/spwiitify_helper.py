#!/usr/bin/env python3
"""Spwiitify helper: sends this computer's Spotify sound to a Wii.

Run it on a Raspberry Pi (or any Linux computer with PulseAudio or PipeWire).
It needs only Python 3.9+ and the `pactl` and `parec` tools.

See PROTOCOL.md for what goes over the network.
"""
import argparse
import base64
import collections
import ipaddress
import json
import os
import shlex
import socket
import struct
import subprocess
import sys
import threading
import time
import unicodedata

RATE = 48000
FRAME_BYTES = 4  # 16-bit stereo
CHUNK = 3840  # 20 ms
MAX_QUEUED_CHUNKS = 25  # 0.5 s, then the oldest sound is dropped
DEFAULT_PORT = 8732
HELLO = b"SPW1"
SINK = "spwiitify"


def log(*args):
    print(*args, file=sys.stderr, flush=True)


def message(kind, payload=b""):
    return kind + b"\0\0\0" + struct.pack(">I", len(payload)) + payload


def plain(text):
    """The Wii's built-in font is ASCII only, so drop accents."""
    text = str(text or "").replace("\u2019", "'").replace("\u2018", "'")
    text = text.replace("\u201c", '"').replace("\u201d", '"')
    text = text.replace("\u2013", "-").replace("\u2014", "-")
    text = unicodedata.normalize("NFKD", text)
    text = "".join(c for c in text if not unicodedata.combining(c))
    return "".join(c if " " <= c <= "~" else "?" for c in text)


class Client:
    """One connected Wii. Sound waits in a short queue so delay can't build up."""

    def __init__(self, sock, address):
        self.sock = sock
        self.address = address
        self.ready = threading.Condition()
        self.sound = collections.deque(maxlen=MAX_QUEUED_CHUNKS)
        self.info = None
        self.closed = False

    def push_sound(self, chunk):
        with self.ready:
            self.sound.append(chunk)
            self.ready.notify()

    def push_info(self, payload):
        with self.ready:
            self.info = payload
            self.ready.notify()

    def close(self):
        with self.ready:
            self.closed = True
            self.ready.notify()
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def send_loop(self):
        try:
            while True:
                with self.ready:
                    if not (self.closed or self.info is not None or self.sound):
                        self.ready.wait(1)
                    if self.closed:
                        return
                    info, self.info = self.info, None
                    chunk = self.sound.popleft() if self.sound else None
                if info is not None:
                    self.sock.sendall(message(b"M", info))
                if chunk is not None:
                    self.sock.sendall(message(b"A", chunk))
                elif info is None:
                    self.sock.sendall(message(b"P"))  # still here, just silent
        except OSError:
            pass
        finally:
            self.close()


class Hub:
    """Passes sound and song details to the connected Wii, and buttons back."""

    def __init__(self):
        self.lock = threading.Lock()
        self.client = None
        self.info = b"\n\n\nidle\n0\n0\n-1"
        self.on_button = lambda button: None

    def attach(self, client):
        with self.lock:
            old, self.client = self.client, client
            client.push_info(self.info)
        if old:
            old.close()

    def detach(self, client):
        with self.lock:
            if self.client is client:
                self.client = None

    def sound(self, chunk):
        client = self.client
        if client:
            client.push_sound(chunk)

    def set_info(self, title, artist, album, status, position, duration, volume):
        fields = [plain(title), plain(artist), plain(album), status,
                  str(int(position)), str(int(duration)), str(int(volume))]
        payload = "\n".join(f[:120] for f in fields).encode("ascii")
        with self.lock:
            self.info = payload
            if self.client:
                self.client.push_info(payload)


def is_local(address):
    ip = ipaddress.ip_address(address)
    return ip.is_private or ip.is_loopback or ip.is_link_local


def serve_client(hub, sock, address):
    client = Client(sock, address)
    try:
        sock.settimeout(5)
        hello = b""
        while len(hello) < len(HELLO):
            part = sock.recv(len(HELLO) - len(hello))
            if not part:
                return
            hello += part
        if hello != HELLO:
            log(f"{address}: not a Spwiitify app, closing")
            return
        sock.sendall(HELLO)
        sock.settimeout(None)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 65536)
        log(f"Wii connected from {address}")
        hub.attach(client)
        threading.Thread(target=client.send_loop, daemon=True).start()
        while True:
            buttons = sock.recv(16)
            if not buttons:
                break
            for button in buttons.decode("ascii", "ignore"):
                hub.on_button(button)
    except OSError:
        pass
    finally:
        client.close()
        hub.detach(client)
        sock.close()
        log(f"{address} disconnected")


def serve(hub, listener):
    while True:
        sock, (address, _) = listener.accept()
        if not is_local(address):
            log(f"Refused {address}: not on the local network")
            sock.close()
            continue
        threading.Thread(target=serve_client, args=(hub, sock, address),
                         daemon=True).start()


# --- Sound sources ---------------------------------------------------------

def make_sink():
    """Create the virtual speaker that Spotify plays into."""
    sinks = subprocess.run(["pactl", "list", "short", "sinks"], text=True,
                           capture_output=True, check=True).stdout
    if any(line.split("\t")[1:2] == [SINK] for line in sinks.splitlines()):
        return
    subprocess.run(["pactl", "load-module", "module-null-sink",
                    f"sink_name={SINK}", f"rate={RATE}", "channels=2",
                    f"sink_properties=device.description={SINK}"],
                   check=True, stdout=subprocess.DEVNULL)


def pump(hub, stream):
    """Read big-endian 16-bit stereo PCM and pass it on."""
    while True:
        chunk = stream.read(CHUNK)
        if len(chunk) < CHUNK:
            return
        hub.sound(chunk)


def capture(hub):
    while True:
        try:
            make_sink()
            with subprocess.Popen(
                    ["parec", f"--device={SINK}.monitor", "--format=s16be",
                     f"--rate={RATE}", "--channels=2", "--latency-msec=40",
                     "--client-name=Spwiitify"],
                    stdout=subprocess.PIPE) as recorder:
                pump(hub, recorder.stdout)
            log("Sound capture stopped, restarting")
        except FileNotFoundError:
            log("Can't find pactl and parec. Install them with:\n"
                "  sudo apt install pulseaudio-utils")
            os._exit(1)
        except subprocess.CalledProcessError as error:
            log(f"Sound server isn't ready ({(error.stderr or '').strip()})")
        time.sleep(3)


def test_tone(hub):
    """A 440 Hz tone, to check the link without Spotify."""
    import math
    wave = b"".join(
        struct.pack(">hh", *[int(8000 * math.sin(2 * math.pi * 440 * n / RATE))] * 2)
        for n in range(RATE))
    hub.set_info("Test tone", "Spwiitify helper", "", "playing", 0, 0, -1)
    start, sent = time.monotonic(), 0
    while True:
        offset = sent * CHUNK % len(wave)
        hub.sound(wave[offset:offset + CHUNK])
        sent += 1
        time.sleep(max(0, start + sent * CHUNK / FRAME_BYTES / RATE - time.monotonic()))


# --- Soloist: song details and buttons -------------------------------------

class WebSocket:
    """The small part of RFC 6455 needed to talk to Soloist on this computer."""

    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=10)
        self.lock = threading.Lock()
        self.buffer = b""
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall(
            f"GET / HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\n"
            f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n".encode())
        while b"\r\n\r\n" not in self.buffer:
            self._fill()
        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise ConnectionError(head.split(b"\r\n")[0].decode("latin-1"))
        self.sock.settimeout(None)

    def _fill(self):
        data = self.sock.recv(65536)
        if not data:
            raise ConnectionError("Soloist closed the connection")
        self.buffer += data

    def _take(self, count):
        while len(self.buffer) < count:
            self._fill()
        data, self.buffer = self.buffer[:count], self.buffer[count:]
        return data

    def _send(self, opcode, data):
        mask = os.urandom(4)
        if len(data) < 126:
            head = bytes([0x80 | opcode, 0x80 | len(data)])
        else:
            head = bytes([0x80 | opcode, 0xFE]) + struct.pack(">H", len(data))
        body = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
        with self.lock:
            self.sock.sendall(head + mask + body)

    def send(self, value):
        self._send(1, json.dumps(value).encode())

    def receive(self):
        whole = b""
        while True:
            first, second = self._take(2)
            length = second & 0x7F
            if length == 126:
                length = struct.unpack(">H", self._take(2))[0]
            elif length == 127:
                length = struct.unpack(">Q", self._take(8))[0]
            data = self._take(length)
            opcode = first & 0x0F
            if opcode == 8:
                raise ConnectionError("Soloist closed the connection")
            if opcode == 9:
                self._send(10, data)
            elif opcode in (0, 1):
                whole += data
                if first & 0x80:
                    return json.loads(whole)

    def close(self):
        self.sock.close()


def dig(value, *path):
    for step in path:
        if isinstance(value, dict):
            value = value.get(step)
        else:
            return None
    return value


class Soloist:
    def __init__(self, hub, host, port):
        self.hub, self.host, self.port = hub, host, port
        self.socket = None
        self.title = self.artist = self.album = ""
        self.status = "idle"
        self.position = self.duration = 0
        self.volume = -1
        hub.on_button = self.button

    def button(self, button):
        connection = self.socket
        if not connection:
            return
        command = {"n": {"command": "skip_next"}, "b": {"command": "skip_prev"},
                   "p": {"command": "pause" if self.status == "playing" else "play"}
                   }.get(button)
        if button in "+-" and self.volume >= 0:
            step = 5 if button == "+" else -5
            self.volume = max(0, min(100, self.volume + step))
            command = {"command": "set_volume", "volume": int(self.volume)}
        if command:
            try:
                connection.send({"type": "command", **command})
            except OSError as error:
                log(f"Soloist didn't take the button press: {error}")

    def handle(self, event):
        kind = event.get("type")
        if kind == "error":
            log(f"Soloist: {event}")
            return
        if kind in ("playback_state", "track_changed"):
            details = dig(event, "item", "decorations") or {}
            self.title = dig(details, "identity", "name") or ""
            names = [dig(c, "entity", "decorations", "identity", "name")
                     for c in details.get("creators") or []]
            self.artist = ", ".join(n for n in names if n)
            self.album = dig(details, "parent", "entity", "decorations",
                             "identity", "name") or ""
            self.duration = dig(details, "playback", "duration_ms") or 0
            if kind == "track_changed":
                self.position = 0
        if kind in ("playback_state", "playback_changed"):
            self.status = event.get("status") or self.status
        if kind in ("playback_state", "position_sync"):
            self.position = dig(event, "position", "position_ms") or 0
        if kind in ("playback_state", "volume_changed"):
            volume = event.get("volume")
            self.volume = self.volume if volume is None else volume
        if kind in ("playback_state", "track_changed", "playback_changed",
                    "position_sync", "volume_changed"):
            self.hub.set_info(self.title, self.artist, self.album, self.status,
                              self.position, self.duration, self.volume)

    def run(self):
        quiet = False
        while True:
            try:
                self.socket = WebSocket(self.host, self.port)
                log("Connected to Soloist")
                quiet = False
                self.socket.send({"type": "command", "command": "get_state"})
                while True:
                    self.handle(self.socket.receive())
            except (OSError, ValueError) as error:
                if not quiet:
                    log(f"Waiting for Soloist at {self.host}:{self.port} ({error})")
                    quiet = True
            if self.socket:
                self.socket.close()
                self.socket = None
                self.hub.set_info("", "", "", "idle", 0, 0, -1)
            time.sleep(3)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--port", type=int, default=DEFAULT_PORT,
                        help="port the Wii connects to (default %(default)s)")
    parser.add_argument("--soloist", default="127.0.0.1:8733", metavar="HOST:PORT",
                        help="where Soloist's --ws option listens (default %(default)s)")
    parser.add_argument("--run", metavar="COMMAND",
                        help="also start this player, with its sound going to the Wii")
    parser.add_argument("--test-tone", action="store_true",
                        help="send a steady tone instead of Spotify")
    args = parser.parse_args()

    hub = Hub()
    listener = socket.create_server(("", args.port))
    log(f"Waiting for the Wii on port {args.port}")
    threading.Thread(target=serve, args=(hub, listener), daemon=True).start()
    if args.test_tone:
        test_tone(hub)
        return
    host, _, port = args.soloist.rpartition(":")
    threading.Thread(target=Soloist(hub, host, int(port)).run, daemon=True).start()
    if args.run:
        make_sink()
        threading.Thread(target=capture, args=(hub,), daemon=True).start()
        player = subprocess.Popen(shlex.split(args.run),
                                  env={**os.environ, "PULSE_SINK": SINK})
        try:
            sys.exit(player.wait())
        finally:
            player.terminate()
    capture(hub)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
